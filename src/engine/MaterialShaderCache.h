#pragma once

#include <BS_thread_pool.hpp>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <span>
#include <string>
#include <vector>

#include "core/Pipeline.h"
#include "core/ShaderCompiler.h"
#include "engine/material/MaterialGenerator.h"

namespace whzengine {
// Hash of what generated material modules compile against besides their own
// source: the Slang build and every .slang file in shaderDirectory (names and
// contents). Changes when an engine shader is edited.
uint64_t ShaderSourceFingerprint(const std::string& shaderDirectory);

// G-buffer pipelines of generated material shaders, by shader key. Compiles
// (Slang to SPIR-V, then the Vulkan pipeline) run on worker threads; the
// render thread publishes finished ones with Collect, so a material draws
// with the default pipeline until its own is ready, and with it for good if
// its compile fails or the cache is full. Reload recompiles every shader
// after the engine shader sources change.
class MaterialShaderCache {
 public:
  // A material shader's pipelines: G-buffer and masked shadow.
  struct Pipelines {
    std::shared_ptr<whzcore::Pipeline> gbuffer, shadow;
  };
  // Creates the pipelines from the module's fragmentWithPicking and
  // fragmentShadow SPIR-V and interfaces. Called on workers.
  using PipelineFactory = std::function<Pipelines(
      const whzcore::CompiledEntryPoint& gbuffer,
      const whzcore::CompiledEntryPoint& shadow, const std::string& name)>;
  struct Options {
    std::string shaderDirectory;
    size_t threads = 1;
    // Distinct keys held at once; Request refuses new keys beyond it.
    size_t maxShaders = 256;
    // When set, each compiled module's source is written here as <key>.slang.
    std::string dumpDirectory;
    // When set, compiled SPIR-V and its reflected interfaces are kept here
    // across runs, named by the shader key and
    // ShaderSourceFingerprint(shaderDirectory), so editing an engine shader or
    // updating Slang never reuses stale code. Cached interfaces are still
    // checked against the current pipeline layout.
    std::string spirvCacheDirectory;
  };
  struct Stats {
    size_t pending = 0, ready = 0, failed = 0, rejected = 0, published = 0;
    // Compiles served from (and written to) the SPIR-V cache.
    size_t spirvHits = 0, spirvWrites = 0;
    // Reloads that found changed sources; recompiles that failed (the
    // previous pipelines stay).
    size_t reloads = 0, reloadFailures = 0;
    double compileMs = 0, pipelineMs = 0;
  };

  MaterialShaderCache(Options options, PipelineFactory factory);
  // Waits for running compiles.
  ~MaterialShaderCache();
  MaterialShaderCache(const MaterialShaderCache&) = delete;
  MaterialShaderCache& operator=(const MaterialShaderCache&) = delete;

  // Host thread. Queues the shader's compile unless its key is known. Returns
  // false when the key is refused because the cache is full.
  bool Request(const std::shared_ptr<const material::MaterialShader>& shader);
  // Host thread. Forgets every key not in live; pipelines that recorded
  // frames still use stay alive through those frames' references.
  void Retain(const std::set<uint64_t>& live);
  // Render thread. Publishes the compiles finished since the last call and
  // returns how many.
  size_t Collect();
  // Blocks until every queued compile has finished, then collects.
  size_t Wait();
  // Host thread. When the engine shader sources' fingerprint changed since
  // the cache was created or last reloaded, recompiles every held shader and
  // returns true. Published pipelines keep drawing until their replacements
  // are collected; a replacement that fails to compile leaves them in place
  // (Error has the diagnostics).
  bool Reload();
  // The published G-buffer pipeline for key; null while pending, after a
  // failure, and for unknown keys.
  std::shared_ptr<whzcore::Pipeline> Find(uint64_t key) const;
  // Its masked shadow pipeline (fragmentShadow), published with it.
  std::shared_ptr<whzcore::Pipeline> FindShadow(uint64_t key) const;
  // Compile diagnostics of a failed key.
  std::string Error(uint64_t key) const;
  Stats GetStats() const;

 private:
  enum class State { Pending, Ready, Failed };
  struct Entry {
    State state = State::Pending;
    Pipelines pipelines;
    std::string error;
    std::shared_ptr<const material::MaterialShader> shader;
    uint64_t generation = 0;  // Of the latest compile queued for it
  };
  struct Result {
    uint64_t key = 0, generation = 0;
    Pipelines pipelines;
    std::string error;
    double compileMs = 0, pipelineMs = 0;
    bool spirvHit = false, spirvWritten = false;
  };
  void Queue(Entry& entry);
  void Compile(const std::shared_ptr<const material::MaterialShader>& shader,
               uint64_t generation, uint64_t fingerprint);

  Options _options;
  uint64_t _fingerprint = 0;  // ShaderSourceFingerprint, at creation or the last Reload
  uint64_t _generation = 0;   // Compiles queued
  PipelineFactory _factory;
  std::map<uint64_t, Entry> _entries;
  Stats _stats;
  // Shared with workers.
  std::mutex _mutex;
  std::vector<Result> _done;
  std::vector<std::unique_ptr<whzcore::ShaderCompiler>> _compilers;  // Idle ones
  std::unique_ptr<BS::thread_pool<>> _pool;
};
}  // namespace whzengine
