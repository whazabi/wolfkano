#pragma once
#include <memory>

#include "core/Context.h"
namespace whzengine {
class DeferredShading {
 public:
  void initPipeline(whzcore::Context& context, const std::string& shaderDirectory,
                    VkFormat depth, uint32_t textureCapacity, bool shadow = false);
  std::shared_ptr<whzcore::Pipeline> pipeline() const { return _pipeline; }

 private:
  std::shared_ptr<whzcore::Pipeline> _pipeline;
};
}  // namespace whzengine
