# Native Hydra renderer

WOLFI implements OpenUSD 26.08's native Hydra 2.0 `HdRenderer` interface.
Scene-index notices populate a renderer-owned session through batching and prim
observers. The renderer uses an application-owned Vulkan Hgi, which must outlive
it. It does not use the renderer's `core` Vulkan wrappers or render-delegate
emulation. `HdLegacyRenderControlInterface` supplies the transitional task/AOV,
settings, convergence, and picking interface.

Implemented primitives include meshes, cameras, render settings, instancers,
basis curves, Preview Surface materials, face subsets, and basic scene lights.
Rendering exposes color, depth, prim ID, and instance ID as Hgi textures; CPU readback happens on `Map()`. Backplates and LOD remain unsupported;
material/light support and its limits are described below.

## Reproducible Linux build

The manifest baseline pins the registry; do not update USD independently of the
host application's runtime. The consumer project retains CMake 3.24 as its
minimum. Building OpenUSD requires CMake >=3.27; vcpkg provisions its own build
tool (the validated USD package used CMake 4.4.4). Python is disabled in this port.

Use a fresh build directory and leave manifest installation enabled:

```sh
cmake -S . -B build-hydra-2608 -G Ninja \
  -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_TOOLCHAIN_FILE="$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" \
  -DBUILD_TESTING=ON
cmake --build build-hydra-2608 \
  --target HdWolfiRendererIntegrationTest HdWolfiPluginDiscoveryTest -j4
ctest --test-dir build-hydra-2608 --output-on-failure -V
```

CMake should resolve `pxr_DIR` under this build's
`vcpkg_installed/x64-linux/share/pxr`, not `/usr/local`. Do not reuse the 26.05
build for this ABI. `make vcpkg-config` resets an existing cache with `--fresh`;
custom options need to be supplied again.

## Tests

- `HdWolfiPluginSupportTest` (`cpu`): discovers and loads the plugin, tests GPU
  disabled, missing/null Hgi, non-Vulkan backend, unsupported Vulkan backend,
  and supported Vulkan arguments. The Hgi probe aborts on any resource access;
  this test needs no graphics context or device.
- `HdWolfiPluginDiscoveryTest` (`gpu`): checks support and creates the native
  renderer through the discovered plugin and its lifetime handle. It deliberately
  does not link against `hdWolfi`.
- `HdWolfiRendererIntegrationTest` (`gpu`): directly constructs the renderer and
  checks actual AOV output, ID/path mapping, dirty resync, basic CPU picking,
  curve ingestion, resizing, mesh removal, and stale-depth clearing.

Run only CPU checks with `ctest --test-dir build-hydra-2608 -L cpu -V`.
GPU tests return **77** if Hgi reports that Vulkan is unavailable; CTest marks
that result **Skipped**. Backend initialization crashes remain failures. A GPU
validation run must include the tests' `PASS` messages and no skipped tests.
GPU tests require host driver/device access.

## Staged plugin

```sh
cmake --install build-hydra-2608 --prefix /tmp/hdwolfi-stage-2608 \
  --config Debug --component HdWolfiPlugin
ln -s "$PWD/build-hydra-2608/vcpkg_installed/x64-linux/debug/lib" \
  /tmp/hdwolfi-stage-2608/lib
LD_DEBUG=libs LD_DEBUG_OUTPUT=/tmp/hdwolfi-2608-loader \
  build-hydra-2608/tests/hydra/HdWolfiPluginDiscoveryTest \
  /tmp/hdwolfi-stage-2608/plugin/usd/hdWolfi/resources
```

The symlink is a local test runtime layout; a deployed host supplies compatible
OpenUSD libraries there. The installed Linux plugin is
`plugin/usd/hdWolfi/libhdWolfi.so`, with metadata in `resources/plugInfo.json`
and RUNPATH `$ORIGIN/../../../lib`. Inspect the loader log to ensure the installed
plugin loaded and OpenUSD resolved to the matching build. `ldd` on the installed
plugin also checks the stage-relative library layout.

See [26.08 validation](VALIDATION-2608.md) for the dependency audit, verified
results, and the separate editor upgrade requirements. See [remaining work](../../plan.md)
for regression gaps and platform/host validation still outstanding.

## Native viewport presentation

The native renderer processes render, AOV-input and presentation task parameters
in the supplied order. AOV-input selects the viewport color/depth textures and
clears stale bindings. Presentation honors `enabled`, destination API,
framebuffer, and region using `HgiInterop`; it introduces no scene delegate,
render delegate or legacy render index. Vulkan output can therefore be displayed
in usdview's OpenGL widget without changing WOLFI's rendering backend.
Executions bracket Hgi frames even when presentation is disabled or absent.
The application must keep its Hgi and presentation context alive until renderer
and interop resources have been destroyed.

Color correction/OCIO, bounding-box overlays, selection postprocessing and
non-color AOV visualization are not implemented by this task bridge. Unsupported
task parameter types produce one warning per renderer/type. Existing WOLFI mesh
highlighting remains available. Integer AOVs are rejected for direct presentation
rather than sent to an incompatible interop sampler. This is viewport
presentation support, not complete support for every Hdx task.

`HdWolfiRendererIntegrationTest` checks disabled presentation without an OpenGL
context and AOV selection/stale-binding removal. The separate GUI regression
`tests/hydra/UsdviewPresentationTest.py` runs with a Python-enabled matching USD
26.08 installation using `testusdview --renderer WOLFI --testScript SCRIPT SCENE`,
where SCENE is `tests/hydra/resources/viewport-quad.usda`. Set
`HGI_ENABLE_VULKAN=1`, select the rebuilt plugin resource directory directly via
`PXR_PLUGINPATH_NAME`, and use matching Python/library paths. Installed launchers
may prepend their installed plugin and accidentally test an older binary.
The GUI test checks blue mesh pixels away from axes/HUD, then resizes and checks
again. It is deliberately separate from GPU tests that need no window system.

## Materials and lights

The native prim factory handles `material`, `geomSubset`, `distantLight`,
`sphereLight`, `rectLight`, `diskLight` and `domeLight`. Observer dirty/removal
notices update renderer-owned session data. Meshes resolve inherited all-purpose
material bindings and face subsets; no delegate adapter is involved.

The initial surface shader supports the universal `UsdPreviewSurface` network:

- Diffuse color, metallic, roughness, emissive color, opacity and opacity threshold.
- Direct `UsdUVTexture` connections to those inputs, including RGB/scalar channel
  selection, scale/bias, source color space, wrapping and missing-file fallback.
- `UsdPrimvarReader_float2` UV sources, including indexed and face-varying primvars.
  Normals honor interpolation; missing normals use flat triangle normals. Normal
  textures use derivative tangent frames. UV seams are preserved per triangle corner.
- Hio texture loading through the host's installed image plugins. Integer images
  upload as RGBA8; floating-point images retain floating-point storage. Textures
  and samplers are cached by asset path/color-space/wrap configuration.
- Up to eight visible scene lights, with color, intensity, exposure, transform and
  color temperature. Distant lights are directional; sphere, rect and disk lights
  currently approximate unshadowed point emitters with inverse-square attenuation.
  Dome lights provide constant ambient illumination. Materials without scene
  lights use a fallback headlight; unbound meshes retain displayColor fallback.
- Opacity cutouts also apply to GPU depth and ID passes. The existing CPU triangle
  picker remains geometric and does not sample texture opacity.

This is a Preview Surface subset, not a general shader compiler. MaterialX,
shader interface indirection, specular-workflow/clearcoat/IOR/displacement inputs,
UV transform graphs, UDIMs, mip generation, filtered transparent compositing,
light linking, area integration/normalization/shaping, shadows and textured dome
lighting are not implemented. Intermediate opacity is not a complete transparency
implementation; use opacity thresholds for cutouts. Unsupported surface/node
connections produce diagnostics. Camera/color-exposure and display transforms
remain separate from these linear surface calculations; usdview's bright default
camera light may clip the UNorm8 output. Disable it when inspecting authored
scene lights.

`tests/hydra/UsdviewSurfaceTest.py` with `tests/hydra/resources/surface.usda`
checks visible texture channels, inherited binding, face-subset overrides,
texture edits, shader disconnection, material/light removal, intensity edits and
opacity cutouts through a real USD stage. Run using the same matching-runtime
`testusdview` setup described above. Performance-plan work remains pending; surface
resources currently rebuild on the shared scene revision, including camera edits.

`UsdviewBistroMaterialTest.py` is an optional smoke test for the locally converted
Bistro stage. It adds a test ambient light, checks material/light/mesh counts and
captures a viewport for visual inspection. Texture creation submits uploads and
collects completed staging resources incrementally to bound the pending upload
queue for large texture sets. The cache currently retains loaded textures until
the renderer is destroyed; an asset budget/eviction policy remains future work.
