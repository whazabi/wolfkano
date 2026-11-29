#pragma once
#include <memory>

#include "core/Context.h"
namespace whzengine {
class LightingPass {
 public:
  void initPipeline(whzcore::Context& context, const std::string& shaderDirectory,
                    VkFormat output, VkFormat depth);
  std::shared_ptr<whzcore::Pipeline> pipeline() const { return _pipeline; }

 private:
  std::shared_ptr<whzcore::Pipeline> _pipeline;
};
}  // namespace whzengine
