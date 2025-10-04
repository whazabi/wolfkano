#pragma once

// Save and undefine X11 macros
#ifdef None
#define X11_NONE_SAVED None
#undef None
#endif

// Include fastgltf headers
#include <fastgltf/core.hpp>
#include <fastgltf/tools.hpp>
#include <fastgltf/types.hpp>

// Restore X11 macros
#ifdef X11_NONE_SAVED
#define None X11_NONE_SAVED
#undef X11_NONE_SAVED
#endif

#include <memory>
#include <vector>

#include "BS_thread_pool.hpp"
#include "Model.h"
#include "core/Context.h"

namespace whzengine {

class GLTFLoader {
 public:
  GLTFLoader() = default;
  ~GLTFLoader() = default;

  std::shared_ptr<Model> load(const std::vector<char>& buffer);
  std::shared_ptr<Model> load(const std::string& filePath);
  template <BS::opt_t Options>
  std::shared_ptr<Model> load(const std::string& filePath, BS::thread_pool<Options>& pool,
                              std::function<void(int, int)> callback);

  /// @brief Produces 4 buffers:
  ///  [0] Vertex buffer
  ///  [1] Index buffer
  ///  [2] Material buffer
  ///  [3] indirect draw cmd buffer
  void convertModel2SingleBuffer(
      const whzcore::Context& ctx, whzcore::CommandQueueManager& queueMgr,
      VkCommandBuffer cmdBuffer, const Model& model,
      std::vector<std::shared_ptr<whzcore::Buffer>>& buffers,
      std::vector<std::shared_ptr<whzcore::Sampler>>& samplers);

  /// @brief Produces  3 buffers:
  ///  [0] Vertex buffer
  ///  [1] Index buffer
  ///  [2] Material buffer
  void convertModel2SingleBufferOptimized(
      const whzcore::Context& context, whzcore::CommandQueueManager& queueMgr,
      VkCommandBuffer cmdBuffer, const Model& model,
      std::vector<std::shared_ptr<whzcore::Buffer>>& buffers,
      std::vector<std::shared_ptr<whzcore::Texture>>& textures,
      std::vector<std::shared_ptr<whzcore::Sampler>>& samplers);

  void convert1MeshPerBuffer(const whzcore::Context& context,
                             whzcore::CommandQueueManager& queueMgr,
                             VkCommandBuffer cmdBuffer, const Model& model,
                             std::vector<std::shared_ptr<whzcore::Buffer>>& buffers,
                             std::vector<std::shared_ptr<whzcore::Texture>>& textures,
                             std::vector<std::shared_ptr<whzcore::Sampler>>& samplers);

  void convert1MeshPerBuffer(const whzcore::Context& context,
                             whzcore::CommandQueueManager& queueMgr,
                             VkCommandBuffer cmdBuffer, const Model& model,
                             std::vector<std::shared_ptr<whzcore::Buffer>>& buffers,
                             std::vector<std::shared_ptr<whzcore::Sampler>>& samplers);

  void waitforLoaded() const { _results.wait(); }

 private:
  void loadMeshes(const fastgltf::Asset& asset, Model& model);
  void loadImages(const fastgltf::Asset& asset, Model& model);
  template <BS::opt_t Options>
  void loadImages(const fastgltf::Asset& asset, Model& model,
                  BS::thread_pool<Options>& pool, std::function<void(int, int)> callback);
  void loadMaterials(const fastgltf::Asset& asset, Model& model);

  BS::multi_future<void> _results;
};

}  // namespace whzengine