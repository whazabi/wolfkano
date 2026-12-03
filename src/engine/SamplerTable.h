#pragma once

#include <volk.h>

#include <cstdint>

namespace whzengine {
// Descriptor set 2 of the G-buffer pipelines holds a fixed table of samplers
// instead of one sampler per texture, so a material picks address modes and
// filtering by index (common.slang mirrors this layout in samplerIndex).
// index = (addressU * kSamplerAddressModes + addressV) * kSamplerFilters + filter
enum class SamplerAddress : uint32_t { Repeat = 0, Clamp = 1, Mirror = 2, Border = 3 };
enum class SamplerFilter : uint32_t { Linear = 0, Nearest = 1 };

inline constexpr uint32_t kSamplerAddressModes = 4;
inline constexpr uint32_t kSamplerFilters = 2;
inline constexpr uint32_t kSamplerTableSize =
    kSamplerAddressModes * kSamplerAddressModes * kSamplerFilters;

constexpr uint32_t SamplerIndex(SamplerAddress u, SamplerAddress v,
                                SamplerFilter filter = SamplerFilter::Linear) {
  return (uint32_t(u) * kSamplerAddressModes + uint32_t(v)) * kSamplerFilters +
         uint32_t(filter);
}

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
