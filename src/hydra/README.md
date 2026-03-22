# Hydra Renderer Integration

This directory contains a Hydra 2.0 `HdRenderer` implementation for the Whazabi renderer, enabling USD/Hydra scene graph integration.

## Overview

The Hydra renderer provides an interface between USD's Hydra framework and the Whazabi Vulkan renderer. This allows you to:

- Load and render USD scenes
- Use Hydra's scene graph management
- Leverage USD's material and lighting systems
- Integrate with DCC tools that support USD/Hydra

## Files

- `Renderer.h/cpp` - Main `HdRenderer` implementation
- `CMakeLists.txt` - Build configuration
- `plugInfo.json.in` - USD plugin discovery configuration
- `README.md` - This file

## Building

The hydra folder is automatically included in the main CMake build when you configure the project. Make sure you have:

1. USD package installed via vcpkg (already configured in vcpkg.json)
2. Run vcpkg install to get the USD dependencies

```bash
vcpkg install
cmake --preset default
cmake --build build
```

## Usage Example

```cpp
#include "hydra/Renderer.h"
#include "pxr/imaging/hd/rendererPluginRegistry.h"

// Load the plugin and create the renderer from a scene index.
// The renderer exposes HdLegacyRenderControlInterface for
// compatibility with existing task-based clients.
```

## Integration Points

The renderer integrates with your existing renderer components:

- **Core**: Uses Buffer, Context, Pipeline, etc. for GPU resource management
- **Engine**: Integrates with Camera, Model loading, and render passes
- **Vulkan**: Leverages the existing Vulkan setup and command submission

## TODO

- Implement specific primitive types (mesh, curves, points)
- Add material and shading integration
- Implement light types
- Add texture/buffer primitive support
- Integrate with existing render passes
- Performance optimizations
