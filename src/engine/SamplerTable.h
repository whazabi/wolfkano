#pragma once

#include <volk.h>

#include "SamplerIndex.h"

namespace whzengine {
constexpr VkSamplerAddressMode VkAddressMode(SamplerAddress a) {
  switch (a) {
    case SamplerAddress::Clamp:
      return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    case SamplerAddress::Mirror:
      return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
    case SamplerAddress::Border:
      return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    default:
      return VK_SAMPLER_ADDRESS_MODE_REPEAT;
  }
}
}  // namespace whzengine
