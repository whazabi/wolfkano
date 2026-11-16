#pragma once
#include <memory>

#include "core/Context.h"
namespace whzengine {
class OffscreenPass;
class DeferredShading {
 public:
  void initOffscreen(whzcore::Context& context, const std::string& shaderDirectory,
                     VkFormat output = VK_FORMAT_UNDEFINED,
                     VkFormat depth = VK_FORMAT_UNDEFINED);
  std::shared_ptr<OffscreenPass> offscreen() const { return _offscreen; }

 private:
  std::shared_ptr<OffscreenPass> _offscreen;
};
}  // namespace whzengine
