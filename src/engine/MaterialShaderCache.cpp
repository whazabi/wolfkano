#include "MaterialShaderCache.h"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>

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
}  // namespace

MaterialShaderCache::MaterialShaderCache(Options options, PipelineFactory factory)
    : _options(std::move(options)), _factory(std::move(factory)) {}

MaterialShaderCache::~MaterialShaderCache() {
  if (_pool) _pool->wait();
}

bool MaterialShaderCache::Request(const std::shared_ptr<const material::MaterialShader>& shader) {
  if (!shader || !shader->key) return false;
  if (_entries.contains(shader->key)) return true;
  if (_entries.size() >= _options.maxShaders) {
    ++_stats.rejected;
    return false;
  }
  _entries[shader->key] = {};
  ++_stats.pending;
  if (!_pool) _pool = std::make_unique<BS::thread_pool<>>(std::max<size_t>(1, _options.threads));
  _pool->detach_task([this, shader] { Compile(shader); });
  return true;
}

void MaterialShaderCache::Compile(const std::shared_ptr<const material::MaterialShader>& shader) {
  Result result{shader->key};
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
      std::ofstream(std::filesystem::path(_options.dumpDirectory) / (KeyName(shader->key) + ".slang"))
          << source;
    }
    auto start = Clock::now();
    const auto spirv = compiler->compile(name, source, "fragmentWithPicking");
    result.compileMs = Ms(start);
    start = Clock::now();
    result.pipeline = _factory(spirv, name);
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
    --_stats.pending;
    auto it = _entries.find(result.key);
    // Retain dropped it while it compiled (and it may have been requested
    // again since, with its own compile).
    if (it == _entries.end() || it->second.state != State::Pending) continue;
    Entry& entry = it->second;
    if (result.pipeline) {
      entry.state = State::Ready;
      entry.pipeline = std::move(result.pipeline);
      ++_stats.ready;
      ++published;
    } else {
      entry.state = State::Failed;
      entry.error = std::move(result.error);
      ++_stats.failed;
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
  return it == _entries.end() ? nullptr : it->second.pipeline;
}

std::string MaterialShaderCache::Error(uint64_t key) const {
  const auto it = _entries.find(key);
  return it == _entries.end() ? std::string() : it->second.error;
}

MaterialShaderCache::Stats MaterialShaderCache::GetStats() const { return _stats; }
}  // namespace whzengine
