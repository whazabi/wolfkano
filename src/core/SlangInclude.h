#pragma once

// This header safely includes slang headers by handling X11 macro conflicts

// We need to include Vulkan/X11 headers first to establish the macros
#include "vk_mem_alloc.h"

// Then undefine the conflicting X11 macros that interfere with slang
#ifdef None
#undef None
#endif
#ifdef Bool
#undef Bool
#endif
#ifdef Status
#undef Status
#endif
#ifdef True
#undef True
#endif
#ifdef False
#undef False
#endif

// Now we can safely include slang headers
#include <slang-com-helper.h>
#include <slang-com-ptr.h>
#include <slang.h>

// Restore X11 macros if needed (optional, but some code might depend on them)
#define None 0L
#define Bool int
#define Status int
#define True 1
#define False 0