# Hydra Render Delegate Integration

This directory contains a Hydra render delegate implementation for the Whazabi renderer, enabling USD/Hydra scene graph integration.

## Overview

The Hydra render delegate provides an interface between USD's Hydra rendering framework and the Whazabi Vulkan renderer. This allows you to:

- Load and render USD scenes
- Use Hydra's scene graph management
- Leverage USD's material and lighting systems
- Integrate with DCC tools that support USD/Hydra

## Files

- `RenderDelegate.h/cpp` - Main render delegate implementation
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
#include "hydra/RenderDelegate.h"
#include "pxr/imaging/hd/engine.h"
#include "pxr/imaging/hd/renderIndex.h"

// Create the render delegate
HdRenderSettingsMap settings;
auto renderDelegate = std::make_unique<HdWolfikanoDelegate>(settings);

// Create Hydra engine and render index
HdEngine engine;
HdRenderIndex renderIndex(&*renderDelegate, HdDriverVector());

// Use the engine to render your USD scene
// ... scene loading and rendering code
```

## Integration Points

The render delegate integrates with your existing renderer components:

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