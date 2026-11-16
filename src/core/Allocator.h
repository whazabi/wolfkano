#pragma once

#include "Utils.h"

// Bind the engine's VMA API locally when linked into a host plugin. OpenUSD can
// export a different VMA build; allocator handles must never cross those APIs.
#if defined(__GNUC__) && !defined(_WIN32)
#ifndef VMA_CALL_PRE
#define VMA_CALL_PRE __attribute__((visibility("hidden")))
#endif
#endif
#include <vk_mem_alloc.h>
