#pragma once

#include <pxr/imaging/hd/dataSource.h>
#include <pxr/usd/sdf/path.h>

#include <filesystem>

#include "Session.h"

PXR_NAMESPACE_OPEN_SCOPE

// The plugin bundle's resources folder (engine shaders, MaterialX library).
std::filesystem::path HdWolfiResourceDirectory();
// MaterialX library root in the bundle (engine/material/MaterialLibrary.h).
std::filesystem::path HdWolfiMaterialLibraryRoot();
// Where HD_WOLFI_DUMP_SHADERS writes documents and shaders: its value when
// that is a directory path, otherwise <temp>/hdwolfi-shaders.
std::filesystem::path HdWolfiDumpDirectory();

// Where compiled material SPIR-V and the Vulkan pipeline cache persist:
// HD_WOLFI_SHADER_CACHE when set (empty or "0" disables caching: returns an
// empty path), else $XDG_CACHE_HOME/hdwolfi, ~/.cache/hdwolfi, or on Windows
// %LOCALAPPDATA%/hdwolfi.
std::filesystem::path HdWolfiCacheDirectory();

// Converts a material prim's network to HdWolfiMaterialData. The network is
// the mtlx render context's, else the universal one; its surface terminal
// becomes a MaterialX document (UsdPreviewSurface nodes are renamed to their
// MaterialX node definitions first). The constants come from the surface
// node's own values. Conversion failures leave mtlx null with a warning.
HdWolfiMaterialData HdWolfiConvertMaterial(const SdfPath& materialPath,
                                           const HdContainerDataSourceHandle& prim);

PXR_NAMESPACE_CLOSE_SCOPE
