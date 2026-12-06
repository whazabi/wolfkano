#include "MaterialShaderCache.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>

#include "core/ShaderCompiler.h"

namespace whzengine {
namespace {
using Clock = std::chrono::steady_clock;
double Ms(Clock::time_point start) {
  return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}
std::string KeyName(uint64_t key) {
  char name[17];
  std::snprintf(name, sizeof(name), "%016llx", static_cast<unsigned long long>(key));
  return name;
}

// SPIR-V cache files: this header, then the G-buffer and shadow words, then
// their serialized interfaces (whzcore::serialize).
struct SpirvFileHeader {
  uint32_t magic = 0x776F6C66;  // "WSPV"
  uint32_t version = 1;
  uint64_t key = 0, fingerprint = 0;
  uint32_t gbufferWords = 0, shadowWords = 0;
  uint32_t gbufferInterfaceBytes = 0, shadowInterfaceBytes = 0;
};
static_assert(sizeof(SpirvFileHeader) == 40);

std::filesystem::path SpirvFile(const std::string& directory, uint64_t key,
                                uint64_t fingerprint) {
  return std::filesystem::path(directory) /
         (KeyName(material::ShaderKey(KeyName(key) + KeyName(fingerprint))) + ".spv");
}

// False for missing, foreign, stale or damaged files, which are then recompiled.
bool ReadSpirv(const std::filesystem::path& file, uint64_t key, uint64_t fingerprint,
               whzcore::CompiledEntryPoint& gbuffer,
               whzcore::CompiledEntryPoint& shadow) {
  std::ifstream in(file, std::ios::binary);
  if (!in) return false;
  const std::string data{std::istreambuf_iterator<char>(in), {}};
  SpirvFileHeader header, expected;
  if (data.size() < sizeof(header)) return false;
  std::memcpy(&header, data.data(), sizeof(header));
  if (header.magic != expected.magic || header.version != expected.version ||
      header.key != key || header.fingerprint != fingerprint || !header.gbufferWords ||
      !header.shadowWords ||
      data.size() != sizeof(header) +
                         4ull * (uint64_t(header.gbufferWords) + header.shadowWords) +
                         header.gbufferInterfaceBytes + header.shadowInterfaceBytes)
    return false;
  const auto* bytes = reinterpret_cast<const uint8_t*>(data.data()) + sizeof(header);
  auto words = [&](std::vector<uint32_t>& out, uint32_t count) {
    out.resize(count);
    std::memcpy(out.data(), bytes, count * 4ull);
    bytes += count * 4ull;
  };
  words(gbuffer.spirv, header.gbufferWords);
  words(shadow.spirv, header.shadowWords);
  try {
    gbuffer.interface =
        whzcore::deserializeShaderInterface({bytes, header.gbufferInterfaceBytes});
    bytes += header.gbufferInterfaceBytes;
    shadow.interface =
        whzcore::deserializeShaderInterface({bytes, header.shadowInterfaceBytes});
  } catch (const std::exception&) {
    return false;
  }
  return true;
}

// Written to a temporary file and renamed, so concurrent writers and crashes
// never leave a torn file under the final name.
bool WriteSpirv(const std::filesystem::path& file, uint64_t key, uint64_t fingerprint,
                const whzcore::CompiledEntryPoint& gbuffer,
                const whzcore::CompiledEntryPoint& shadow) {
  static std::atomic<uint64_t> counter{0};
  std::error_code error;
  std::filesystem::create_directories(file.parent_path(), error);
  const auto temporary = std::filesystem::path(file).concat(
      ".tmp" + std::to_string(counter++) + "-" +
      KeyName(uint64_t(std::hash<std::thread::id>{}(std::this_thread::get_id()))));
  const auto gbufferInterface = whzcore::serialize(gbuffer.interface);
  const auto shadowInterface = whzcore::serialize(shadow.interface);
  SpirvFileHeader header;
  header.key = key;
  header.fingerprint = fingerprint;
  header.gbufferWords = uint32_t(gbuffer.spirv.size());
  header.shadowWords = uint32_t(shadow.spirv.size());
  header.gbufferInterfaceBytes = uint32_t(gbufferInterface.size());
  header.shadowInterfaceBytes = uint32_t(shadowInterface.size());
  {
    std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
    auto write = [&](const void* data, size_t bytes) {
      out.write(static_cast<const char*>(data), std::streamsize(bytes));
    };
    write(&header, sizeof(header));
    write(gbuffer.spirv.data(), gbuffer.spirv.size() * 4);
    write(shadow.spirv.data(), shadow.spirv.size() * 4);
    write(gbufferInterface.data(), gbufferInterface.size());
    write(shadowInterface.data(), shadowInterface.size());
    if (!out) {
      std::filesystem::remove(temporary, error);
      return false;
    }
  }
  std::filesystem::rename(temporary, file, error);
  if (error) std::filesystem::remove(temporary, error);
  return !error;
}
}  // namespace

uint64_t ShaderSourceFingerprint(const std::string& shaderDirectory) {
  std::vector<std::filesystem::path> files;
  std::error_code error;
  for (const auto& entry : std::filesystem::directory_iterator(shaderDirectory, error))
    if (entry.path().extension() == ".slang") files.push_back(entry.path());
  std::sort(files.begin(), files.end());
  std::ostringstream all;
  all << "wolfi-material-spirv 1\n" << whzcore::SlangBuildTag() << "\n";
  for (const auto& file : files) {
    std::ifstream in(file, std::ios::binary);
    all << file.filename().string() << "\n" << in.rdbuf() << "\n";
  }
  return material::ShaderKey(all.str());
}

MaterialShaderCache::MaterialShaderCache(Options options, PipelineFactory factory)
    : _options(std::move(options)), _factory(std::move(factory)) {
  _fingerprint = ShaderSourceFingerprint(_options.shaderDirectory);
}

MaterialShaderCache::~MaterialShaderCache() {
  if (_pool) _pool->wait();
}

bool MaterialShaderCache::Request(
    const std::shared_ptr<const material::MaterialShader>& shader) {
  if (!shader || !shader->key) return false;
  if (_entries.contains(shader->key)) return true;
  if (_entries.size() >= _options.maxShaders) {
    ++_stats.rejected;
    return false;
  }
  Entry& entry = _entries[shader->key];
  entry.shader = shader;
  Queue(entry);
  return true;
}

void MaterialShaderCache::Queue(Entry& entry) {
  entry.generation = ++_generation;
  ++_stats.pending;
  if (!_pool)
    _pool = std::make_unique<BS::thread_pool<>>(std::max<size_t>(1, _options.threads));
  _pool->detach_task(
      [this, shader = entry.shader, generation = entry.generation,
       fingerprint = _fingerprint] { Compile(shader, generation, fingerprint); });
}

bool MaterialShaderCache::Reload() {
  const uint64_t fingerprint = ShaderSourceFingerprint(_options.shaderDirectory);
  if (fingerprint == _fingerprint) return false;
  _fingerprint = fingerprint;
  ++_stats.reloads;
  for (auto& [key, entry] : _entries) Queue(entry);
  return true;
}

void MaterialShaderCache::Compile(
    const std::shared_ptr<const material::MaterialShader>& shader, uint64_t generation,
    uint64_t fingerprint) {
  Result result{shader->key, generation};
  std::unique_ptr<whzcore::ShaderCompiler> compiler;
  {
    std::lock_guard lock(_mutex);
    if (!_compilers.empty()) {
      compiler = std::move(_compilers.back());
      _compilers.pop_back();
    }
  }
  const std::string name = "material_" + KeyName(shader->key);
  try {
    if (!compiler)
      compiler = std::make_unique<whzcore::ShaderCompiler>(
          std::vector<std::string>{_options.shaderDirectory});
    const std::string source = material::GBufferModuleSource(*shader);
    if (!_options.dumpDirectory.empty()) {
      std::filesystem::create_directories(_options.dumpDirectory);
      std::ofstream(std::filesystem::path(_options.dumpDirectory) /
                    (KeyName(shader->key) + ".slang"))
          << source;
    }
    auto start = Clock::now();
    std::vector<whzcore::CompiledEntryPoint> compiled(2);
    const bool cached = !_options.spirvCacheDirectory.empty();
    const auto file =
        cached ? SpirvFile(_options.spirvCacheDirectory, shader->key, fingerprint)
               : std::filesystem::path();
    result.spirvHit =
        cached && ReadSpirv(file, shader->key, fingerprint, compiled[0], compiled[1]);
    if (!result.spirvHit) {
      compiled = compiler->compile(
          name, source,
          std::vector<std::string>{"fragmentWithPicking", "fragmentShadow"});
      if (cached)
        result.spirvWritten =
            WriteSpirv(file, shader->key, fingerprint, compiled[0], compiled[1]);
    }
    result.compileMs = Ms(start);
    start = Clock::now();
    result.pipelines = _factory(compiled[0], compiled[1], name);
    if (!result.pipelines.gbuffer || !result.pipelines.shadow)
      throw std::runtime_error("pipeline creation failed");
    result.pipelineMs = Ms(start);
  } catch (const std::exception& e) {
    result.error = e.what();
    if (result.error.empty()) result.error = "unknown error";
  }
  std::lock_guard lock(_mutex);
  if (compiler) _compilers.push_back(std::move(compiler));
  _done.push_back(std::move(result));
}

size_t MaterialShaderCache::Collect() {
  std::vector<Result> done;
  {
    std::lock_guard lock(_mutex);
    done.swap(_done);
  }
  size_t published = 0;
  for (auto& result : done) {
    _stats.compileMs += result.compileMs;
    _stats.pipelineMs += result.pipelineMs;
    _stats.spirvHits += result.spirvHit;
    _stats.spirvWrites += result.spirvWritten;
    --_stats.pending;
    auto it = _entries.find(result.key);
    // Only the latest compile of a held key counts: Retain may have dropped
    // the key (and it may have been requested again since), and Reload
    // supersedes earlier compiles.
    if (it == _entries.end() || it->second.generation != result.generation) continue;
    Entry& entry = it->second;
    const State previous = entry.state;
    if (result.error.empty()) {
      if (previous != State::Ready) ++_stats.ready;
      if (previous == State::Failed) --_stats.failed;
      entry.state = State::Ready;
      entry.pipelines = std::move(result.pipelines);
      entry.error.clear();
      ++published;
    } else if (previous == State::Ready) {
      // A reload that does not compile keeps the working pipelines.
      entry.error = std::move(result.error);
      ++_stats.reloadFailures;
      std::fprintf(stderr, "Wolfi: material shader %s keeps its previous pipelines: %s\n",
                   KeyName(result.key).c_str(), entry.error.c_str());
    } else {
      if (previous == State::Pending) ++_stats.failed;
      entry.state = State::Failed;
      entry.error = std::move(result.error);
    }
  }
  _stats.published += published;
  return published;
}

size_t MaterialShaderCache::Wait() {
  if (_pool) _pool->wait();
  return Collect();
}

void MaterialShaderCache::Retain(const std::set<uint64_t>& live) {
  std::erase_if(_entries, [&](const auto& item) {
    if (live.contains(item.first)) return false;
    // Pending keys stay counted until their result arrives.
    if (item.second.state == State::Ready) --_stats.ready;
    if (item.second.state == State::Failed) --_stats.failed;
    return true;
  });
}

std::shared_ptr<whzcore::Pipeline> MaterialShaderCache::Find(uint64_t key) const {
  const auto it = _entries.find(key);
  return it == _entries.end() ? nullptr : it->second.pipelines.gbuffer;
}

std::shared_ptr<whzcore::Pipeline> MaterialShaderCache::FindShadow(uint64_t key) const {
  const auto it = _entries.find(key);
  return it == _entries.end() ? nullptr : it->second.pipelines.shadow;
}

std::string MaterialShaderCache::Error(uint64_t key) const {
  const auto it = _entries.find(key);
  return it == _entries.end() ? std::string() : it->second.error;
}

MaterialShaderCache::Stats MaterialShaderCache::GetStats() const { return _stats; }
}  // namespace whzengine
