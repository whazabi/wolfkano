#pragma once

#include <cstdint>

// Free of Vulkan headers, so whazabi_material can compute sampler indices.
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
}  // namespace whzengine
