# Native Hydra renderer

WOLFI implements OpenUSD 26.08's native Hydra 2.0 `HdRenderer` interface.
Scene-index notices populate a renderer-owned session through batching and prim
observers. WOLFI owns a headless Vulkan device, queue, and render targets through
`whzcore::Context`. The Hydra plugin translates scene data and host tasks for
`whzengine::Renderer`. `HdLegacyRenderControlInterface` supplies task execution,
AOVs, settings, convergence, and picking.

Implemented primitives include meshes, cameras, render settings, instancers,
basis curves, MaterialX and UsdPreviewSurface materials, face subsets, and basic scene lights.
Color, depth, prim ID, and instance ID render on WOLFI's device. Explicit
`Map()` calls read them back, and explicit requests for Hgi textures populate
host-compatible textures on demand.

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

- `HdWolfiPluginSupportTest` (`cpu`) checks discovery and the support contract
  with GPU rendering disabled, no Hgi, and both OpenGL and Vulkan Hgi probes.
- `HdWolfiPluginDiscoveryTest` (`gpu`) loads the native plugin through USD's
  registry. It links against USD directly and resolves `hdWolfi` at runtime.
- `HdWolfiHeadlessTest` (`gpu`) renders and reads AOVs without a host Hgi.
- `HdWolfiSceneSnapshotTest` (`cpu`): verifies immutable geometry sharing, old
  snapshot lifetime, concurrent snapshots, instance edits and replacement ownership.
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

The renderer processes render, AOV-input, and presentation tasks in order.
With stock Linux `usdview`, the present task composites into the OpenGL viewport.
On compatible GPU and driver pairs, it samples color and depth rendered into
Vulkan allocations imported by GL. Binary semaphores order each handoff and
return ownership to Vulkan. The GPU-copy path uses one image copy per output
that needs a separate importable allocation. The staging path reads back and
uploads the outputs when GPU sharing is unavailable.

Use `WOLFI_FORCE_GPU_COPY=1` or `WOLFI_FORCE_STAGING=1` to test the respective
fallback. The render stats expose `wolfiOwnsVulkanDevice`,
`wolfiVulkanDevice`, `wolfiDynamicRendering`, and `wolfiPresentationMode`.
`wolfiPresentationOutputs` reports the mode and selection reason for color and
depth individually. `wolfiPresentationCopies`, `wolfiPresentationStaging`,
`wolfiPresentationWaits`, and `wolfiSharedImageImports` count transfers, fence
waits, and successful imports.

Each of the two render slots imports color and depth once for its allocation
generation. The four presentation command slots retain the images through
release and reacquire. A command waits on the oldest slot's fence when the
ring is full. GL submits the return signal before Vulkan queues its wait. A
rejected wait or signal retires the affected allocations and selects staging for
that output on the next render. A shared GLX cleanup context lets WOLFI delete
interop objects after the viewport context has been replaced or destroyed.

## HgiVulkan hosts

A host that runs HgiVulkan without a current OpenGL context, such as the
Wolfi editor, receives its AOVs without a copy. WOLFI creates its device on
the host's GPU, matched by device and driver UUID. Each render buffer slot is
an exportable host texture (`HgiVulkan::CreateTextureForInterop`) whose memory
WOLFI imports, so `GetResource` returns the texture WOLFI rendered into.

Each frame hands the images over on the GPU. The host releases them to an
external queue family and signals a binary semaphore. WOLFI waits on it,
renders, releases the images back in the layout the host tracks, and signals a
second semaphore. The host queue waits on that before its later work and
acquires the images. Neither side waits on the CPU. `Map` and copies to another
Hgi first wait for the host queue to go idle.

`HgiVulkanBridge.cpp` is the only translation unit that includes HgiVulkan
headers. It extracts handles and makes no Vulkan calls, because HgiVulkan
declares the loader prototypes under the same names as volk's pointers.
`VulkanHost.cpp` loads the host device functions it needs through
`vkGetDeviceProcAddr`.

When a GL context is current (usdview with HgiGL or HgiVulkan), WOLFI keeps the
OpenGL presentation path above. `WOLFI_FORCE_STAGING=1` disables host sharing,
as does a host without native interop or on another GPU. Those cases read back
and upload each AOV. `wolfiVulkanHostSharing` reports `shared` or the reason it
is unavailable, and `wolfiVulkanHostFrames` counts the frames handed over.
Sharing is implemented for Linux (opaque file descriptors) only.

A color-correction task in `sRGB` mode (usdview's default) makes the engine's
final display pass sRGB-encode its linear output, so the viewport matches Storm and dome
images look like their source files; `disabled` keeps linear output and
`openColorIO` is approximated by sRGB with a warning. Bounding-box overlays,
selection postprocessing and non-color AOV visualization are not implemented by
this task bridge. Unsupported
task parameter types produce one warning per renderer/type. Existing WOLFI mesh
highlighting remains available. Integer AOVs are rejected for direct presentation
rather than sent to an incompatible interop sampler. This is viewport
presentation support, not complete support for every Hdx task.

`HdWolfiRendererIntegrationTest` checks disabled presentation without an OpenGL
context and AOV selection/stale-binding removal. The separate GUI regression
`tests/hydra/UsdviewPresentationTest.py` runs with a Python-enabled matching USD
26.08 installation using `testusdview --renderer WOLFI --testScript SCRIPT SCENE`,
where SCENE is `tests/hydra/resources/viewport-quad.usda`. Leave
`HGI_ENABLE_VULKAN` unset for the stock GL host test. Repeat with
`HGI_ENABLE_VULKAN=1` on a Vulkan-enabled OpenUSD build. Select the rebuilt plugin directly via
`PXR_PLUGINPATH_NAME`, and use matching Python/library paths. Installed launchers
may prepend their installed plugin and accidentally test an older binary.
The GUI test checks viewport color, picking, foreground and background depth
compositing, repeated resize, and import reuse. `WOLFI_TEST_RENDERER_SWITCH=1`
also switches to Storm and back. `HdWolfiPresentationContextTest` exercises
public `GetAovTexture()`, a caller-provided framebuffer, GL state preservation,
presenting one frame to two framebuffers, and repeated destruction and
recreation of the GL context. See the
[acceptance record](VALIDATION-2608.md#owned-vulkan-presentation-acceptance--2026-11-26).

## Geometry synchronization

HdWolfi uses up to eight CPU threads, including the render thread, to prepare
uncached geometry and fill bindless batches. Set `HD_WOLFI_GEOMETRY_WORKERS` to
a positive integer before starting the host to override the default. The OpenUSD
work concurrency limit caps the effective count. A value of one runs inline.
Texture decoding has its own concurrency setting.

Mesh dirty notices rebuild geometry only for topology, `points`, `normals` and
float2 (UV) primvars; other animated primvars, such as DCC custom attributes,
are ignored. Edits that leave the renderer-visible state unchanged are dropped,
and transform-only edits update the session without a mesh revision, so the
engine moves draws without rebuilding geometry or batches. A notice that dirties
only `xform` reads just the matrix, queued with the geometry work below so many
moving prims are read in parallel.

Mesh geometry work, including initial population, is queued and run in parallel
by `HdWolfiSession::RunQueuedSyncs` at the start of each execution, using the
OpenUSD Work concurrency limit. A dirty `points` (and optionally `normals`)
primvar with an unchanged point count reuses the previous topology,
triangulation and UVs, recomputing only positions, corner normals and the
center; face-varying normal edits use the full path. `wolfiPrimSyncs` and
`wolfiPrimSyncMs` count this work, and `wolfiBatchPatches` counts in-place
engine batch updates.

`HdWolfiAnimationBenchmark SCENE [frames] [width] [height]` loads a stage through
UsdImaging scene indices and steps through its time range headlessly. It
reports load time, per-frame cost, averaged GPU pass timestamps (independent of
presentation pacing) and upload statistics. A stage without a time range
measures stationary frames. `WOLFI_BENCH_WARMUP=N` renders N stationary frames
first, keeping texture streaming and dome uploads out of the measurement.
`WOLFI_BENCH_START` selects the start time and `WOLFI_BENCH_DUMP=FILE.ppm` writes the final image,
so a run animated to time T can be compared with a fresh load at T. On
`Highway_Accident_V02.usdc` (1039 meshes, 14.4M triangles, 60 animated
transforms, 1280x720) playback went from 1100 ms to 22 ms per frame, and
per-frame uploads from 2.9 GB to 148 KB of draw transforms. With 12 deforming
393k-triangle grids added (animated `points`), playback went from 1093 ms to
27 ms per frame, uploading only the deformed 75 MB, and the first frame from
3.9 s to 2.6 s.

`GetRenderStats()` reports the configured count as `wolfiGeometryWorkers`.
`wolfiBatchPlanMs`, `wolfiBatchFillMs`, `wolfiGeometryPrepareMs`, and
`wolfiBufferStagingMs` accumulate wall time over the renderer's lifetime.
`wolfiBufferCopySubmitMs` includes recording, submission, and completion.
`wolfiBufferSlotWaitMs` and `wolfiBufferFenceWaitMs` isolate the waits for
a reusable command slot and for the submitted copies, respectively.
`wolfiBufferCopyBytes` and `wolfiBufferCopyFlushes` count geometry buffer
transfers. Use counter differences to measure a single scene edit. See the
[Koenigsegg measurements](../../tests/hydra/resources/resource-sync-performance-2026-11-27.md).

## Materials and lights

The native prim factory handles `material`, `geomSubset`, `distantLight`,
`sphereLight`, `rectLight`, `diskLight` and `domeLight`. Observer dirty/removal
notices update renderer-owned session data. Meshes resolve inherited all-purpose
material bindings and face subsets; no delegate adapter is involved.

Materials are MaterialX. The plugin asks for the `mtlx` render context
(`outputs:mtlx:surface`) and falls back to the universal network
(`outputs:surface`). `MaterialNetwork.cpp` converts the surface terminal's
network with hdMtlx (`HdMtlxCreateMtlxDocumentFromHdMaterialNetworkInterface`)
against the bundled library (`resources/materialx`). The engine generates and
compiles a shader per graph shape (`src/engine/README.md`). Before converting:

- UsdPreviewSurface nodes are renamed to their MaterialX definitions
  (`ND_UsdPreviewSurface_surfaceshader`, `ND_UsdUVTexture_23`,
  `ND_UsdPrimvarReader_*`, `ND_UsdTransform2d`).
- Asset paths are replaced by their resolved paths.
- USD wrap modes become MaterialX address modes (`repeat` is `periodic`).
- `sourceColorSpace` becomes the file's `colorspace`: `sRGB` decodes, `raw`
  does not, and `auto` decodes textures feeding `diffuseColor`, `emissiveColor`
  or `specularColor`.
- Nodes are matched to their definitions: undeclared inputs (Bistro's
  UsdPreviewSurface `specular`) and empty parameters are dropped, parameters
  take the definition's types (USD `float4` for a `color4` scale), and a
  connection whose output type differs from the input's goes through a
  `convert` node (a texture's `color3` into the `vector3` normal). hdMtlx
  would otherwise write documents that fail MaterialX validation, with a
  warning per material.

Until a material's shader has compiled (or when conversion or generation fails),
the engine draws constants read from the surface node: base or diffuse color,
emission, metallic and roughness. Frames stay unconverged while shaders
compile, so usdview keeps drawing and usdrecord waits for the final image.
Compiled material shaders persist across sessions in `HD_WOLFI_SHADER_CACHE`
(default `$XDG_CACHE_HOME/hdwolfi`, else `~/.cache/hdwolfi`; on Windows
`%LOCALAPPDATA%/hdwolfi`; empty or `0` disables it): SPIR-V in `spirv/` and
the Vulkan pipeline cache in `pipelines.bin`. A warm cache turns a material
shader's ~100–300 ms of Slang into about a millisecond. The CTest Hydra tests
use a cache in the build tree.
MaterialX `filename` inputs with `<UDIM>` load the tiles 1001 to 1100 found
next to the first one. `HD_WOLFI_WATCH_SHADERS=1` recompiles material shaders when the bundle's
`resources/engine-shaders` change (for example `material_surfaces.slang`),
at the next redraw; failed edits keep the previous shaders and print Slang's
diagnostics. Lighting and the other fixed passes do not reload.
`HD_WOLFI_DUMP_SHADERS` writes each converted document (`.mtlx`) and generated
module (`<key>.slang`) to its value when that is a directory path, else to
`<temp>/hdwolfi-shaders`.

hdWolfi links hdMtlx, so the host USD must be built with MaterialX
(`libusd_hdMtlx`); `.mtlx` file references also need usdMtlx. The plugin
bundles the MaterialX libraries the engine uses. Host and plugin must share
one MaterialX build (shared libraries, same version), or each gets its own
registry.

`tools/build-usdview-host.sh [PREFIX]` builds such a host on Linux: OpenUSD
26.08 with vcpkg's usd port patches, Python, usdview, Vulkan and MaterialX,
against the renderer's vcpkg tree (`build/vcpkg_installed`, from
`make configure`) and an existing Python 3.12 runtime with PySide6
(`HOST_PYTHON`, default `/opt/openusd/26.08/python`). It then builds and
installs the plugin into the same prefix (default `~/opt/openusd/26.08-mtlx`),
rewrites run paths relative to the prefix, and writes launchers
(`launchers/usdview`, `testusdview`, `usdview-wolfi`, `usdpython`). The
launchers set `PXR_MTLX_STDLIB_SEARCH_PATHS` to the prefix's MaterialX
`libraries`; without it hdMtlx and usdMtlx look in the build-time vcpkg path.
The `/opt/openusd/26.08` install predates MaterialX support and cannot load
the current plugin. The prefix is relocatable (run paths and launchers are
relative to it; `share/pxr` keeps absolute paths, used only to build plugins),
so build as a user and copy it into place; `/opt` needs root:

```sh
tools/build-usdview-host.sh                  # ~/opt/openusd/26.08-mtlx
sudo cp -a ~/opt/openusd/26.08-mtlx /opt/openusd/26.08-mtlx
```

Geometry, textures and lights:

- Primvar texture coordinates, including indexed and face-varying primvars.
  Normals honor interpolation; missing normals use flat triangle normals. Normal
  textures use authored or generated tangents. UV seams and tangent handedness
  seams keep separate vertices; other shared corners are welded.
- Hio texture loading through the host's installed image plugins. Integer images
  upload as RGBA8; floating-point images retain floating-point storage, both with
  a full mip chain. Textures are cached by asset path and color space; wrap
  modes select one of the renderer's 32 shared samplers.
- Up to 16 visible scene lights with color, intensity, exposure, transform,
  color temperature and independent shadows. Sphere, rect and disk lights use
  point-light shading unless they have a shaping cone; rect and disk lights emit
  only into their front (-Z) hemisphere. As in Storm, lights without `normalize`
  scale their intensity by the emitter's facing area (`radius`, `width`/`height`)
  and distant lights by the solid angle of `angle`. Unauthored inputs use the
  UsdLux fallbacks, including the distant light's sun-like intensity of 50000. Dome lights read
  `texture:file` (latlong or automatic `texture:format`; other formats warn and
  fall back to a uniform dome). Like EEVEE's world lighting, the radiance
  above a threshold in up to five of the image's brightest spots becomes
  shadowed directional suns; the rest lights through spherical harmonics and
  a prefiltered reflection probe, occluded by SSAO. The image
  shows as the background.
  Meshes without a supported material use their displayColor.
- Partial opacity is a screen-space dither in the G-buffer pass (color, depth
  and IDs) that TAA resolves; shadow maps cut out MaterialX materials whose
  opacity is connected or below 1 with the same dither. CPU picking is geometric.

Displacement, filtered transparent compositing,
light linking, area integration, dome `poleAxis`, mirrored-ball
or cube-map dome formats and multiple simultaneous domes are not implemented. SSAO and scene-light shadows are enabled by default.
Unsupported surface/node
connections produce diagnostics. Camera/color-exposure and display transforms
remain separate from these linear surface calculations; usdview's bright default
camera light may clip the UNorm8 output. Disable it when inspecting authored
scene lights.

`tests/hydra/UsdviewSurfaceTest.py` with `tests/hydra/resources/surface.usda`
checks visible texture channels, inherited binding, face-subset overrides,
texture edits, shader disconnection, material/light removal, intensity edits,
texture scale, constant colors, and opacity (texture alpha and an opacity of 0
cutting the surface away) through a real USD stage. Run it with the
MaterialX-enabled host's `launchers/testusdview --renderer WOLFI --testScript
../UsdviewSurfaceTest.py surface.usda` from `tests/hydra/resources`. Surface resources are incremental:
camera/state/light changes retain local-space vertex buffers. See the performance-plan implementation record for measurements.

`UsdviewBistroMaterialTest.py` is an optional smoke test for the locally converted
Bistro stage. It adds a test ambient light, checks material/light/mesh counts and
captures a viewport for visual inspection. Texture creation submits uploads and
collects completed staging resources incrementally to bound the pending upload
queue for large texture sets. The cache currently retains loaded textures until
the renderer is destroyed; an asset budget/eviction policy remains future work.


## Performance build and verification

See [the validation record](VALIDATION-2608.md) for the implementation and
raw timing records. Geometry is immutable and shared by snapshots. Mesh state,
material/subset changes and shared lighting update their own GPU resources;
local-space vertex buffers survive camera, transform and visibility changes.
Deferred geometry writes the G-buffer, depth and both integer IDs together,
using the generated material shaders (or the default shader). Engine lighting resolves the G-buffer into the host
color target; engine curves preserve scene depth. GPU frustum culling packs
visible draws and supplies the indirect draw count per batch. Two
completion-protected frame slots avoid waiting at the end of every render.
Opaque geometry needs no CPU depth sort.

Render stats expose cumulative `wolfiSurfaceVertexUploads`,
`wolfiSurfaceParameterUploads`, `wolfiLightingUploads`, `wolfiBindingUpdates` and
`wolfiCurveVertexUploads`, plus the last `wolfiSceneUpdateMs` (scene index notices
and queued prim syncs), `wolfiSnapshotMs`, `wolfiResourceSyncMs` and `wolfiDrawMs`
CPU durations. The draw duration includes submission and any frame-slot wait;
it is not a GPU timestamp measurement. On queues supporting timestamps, the engine
also exposes `wolfiGeometryGpuMs`, `wolfiLightingGpuMs`, `wolfiCullingGpuMs`,
`wolfiSsaoGpuMs`, `wolfiShadowGpuMs` and `wolfiCurvesGpuMs`. These are GPU timings
from a completed frame slot. `wolfiEngineAllocationBytes` covers the engine VMA
allocator (not host AOVs or driver allocations); `wolfiGbufferBytes` covers the
internal G-buffer images across both slots.

The validated optimized build is `build-hydra-2608/usdview/wolfi-perf`. To recreate
it against the existing Python-enabled runtime and dependency tree on Linux:

```sh
cmake -S . -B build-hydra-2608/usdview/wolfi-perf -G Ninja \
  -DCMAKE_BUILD_TYPE=RelWithDebInfo -DBUILD_TESTING=ON \
  -DCMAKE_TOOLCHAIN_FILE="$VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" \
  -DVCPKG_MANIFEST_MODE=OFF \
  -DVCPKG_INSTALLED_DIR="$PWD/build-hydra-2608/vcpkg_installed" \
  -Dpxr_DIR="$PWD/build-hydra-2608/usdview/stage/share/pxr" \
  -DPython3_EXECUTABLE="$PWD/build-hydra-2608/usdview/stage/python/bin/python3.12" \
  -DPython3_INCLUDE_DIR="$PWD/build-hydra-2608/usdview/stage/python/include/python3.12" \
  -DPython3_LIBRARY="$PWD/build-hydra-2608/usdview/stage/python/lib/libpython3.12.so" \
  '-DCMAKE_MAP_IMPORTED_CONFIG_RELWITHDEBINFO=DEBUG;RELEASE;'
cmake --build build-hydra-2608/usdview/wolfi-perf \
  --target HdWolfiRendererIntegrationTest HdWolfiPluginDiscoveryTest HdWolfiSceneSnapshotTest -j4
ctest --test-dir build-hydra-2608/usdview/wolfi-perf --output-on-failure -V
```

This optimizes the plugin while retaining the matching existing USD libraries.
The imported-config fallback also supports Python/loader targets that expose
only release or configuration-independent locations.

`UsdviewPerformanceTest.py` records startup separately from its stationary and
camera-tumble samples and checks for camera-driven vertex, parameter, or binding
rebuilds. It defaults to 60 samples per phase. Set `WOLFI_BENCHMARK_OUTPUT` for the JSON result. Use the direct Python
runtime with matching `PYTHONPATH`/`LD_LIBRARY_PATH` and
`PXR_PLUGINPATH_NAME` pointing at
`wolfi-perf/plugin/usd/RelWithDebInfo/hdWolfi/resources`. The installed launchers
can prepend an older plugin; select the test bundle directly. See the validation
record for the measured scene/viewport and material/light configuration.


## Texture-loading performance

Texture reads/decompression use a bounded producer/consumer queue with up to
8 CPU workers, capped by the host's OpenUSD Work concurrency limit minus the
calling thread. A limit of one uses the serial path. Workers bind the host's
asset resolver context; the Python GIL is released while the pipeline runs.
Completed images upload immediately on the calling host thread while workers
continue decoding. This removes the former barrier between each four-image
batch and its uploads. GPU resource creation, submission and cache mutation stay
on the calling thread, using the host's tracked command queue. Per-image completed submissions bound
staging memory. Scheduling/cache/upload ownership lives in the engine; Hydra
supplies Hio decoding with the asset resolver context.

Header inspection estimates decoded output plus native/decompress scratch.
Reservations cover active decodes and queued results until upload completes,
with a 512 MiB estimated working budget. A single oversized image runs alone.
This bounds estimated pipeline working data, not total process RSS or GPU memory;
image-plugin scratch can vary. Only materials referenced by meshes/face subsets
are prefetched, and existing texture cache entries are reused. The persistent
texture cache itself remains unbudgeted.

8-bit RGBA images read directly into upload storage. RGB, gray and gray/alpha
images expand in byte storage without conversion through float RGBA. HDR images
retain float storage and the existing 16-bit conversion behavior is preserved.
No texture resolution or precision budget was reduced to obtain the speedup.

On the local Bistro stage, startup fell from 60.4 s (serial) to 26.3 s
(four-request batches), then 13.8 s (pipelined); Storm measured 23.6 s with the
same Vulkan runtime. The final texture pipeline took 5.8 s, overlapping 4.1 s of
GPU creation/upload with CPU decoding. Eight workers used a peak estimated
480 MiB of the 512 MiB budget. Every WOLFI run created 409 cache entries and
uploaded 5,503,109,212 bytes. These single runs include initial rendering and do
not control OS/driver caches; they do not establish a general renderer ranking.
Storm's decode-then-commit scheduling can produce a burst of GPU allocations;
the GPU memory graph alone does not measure time until a scene is ready.

Stats expose `wolfiTextureLoads`, `wolfiTextureBytes`, `wolfiTextureReadMs`,
`wolfiTextureConvertMs`, `wolfiTextureUploadMs`, `wolfiTextureDecodeWallMs` and
`wolfiTexturePipelineWallMs`. Read/conversion values sum per-image tasks and
overlap when parallel. Decode wall time includes budget waits; pipeline wall time
includes header inspection and main-thread uploads. They overlap and must not be
added together. Worker count, peak/largest estimated working bytes and the budget
are exposed as `wolfiTextureDecodeWorkers`, `wolfiTexturePeakWorkingBytes`,
`wolfiTextureLargestWorkingBytes` and `wolfiTextureWorkingBudgetBytes`.
`UsdviewLoadingTest.py` writes startup/stats JSON via `LOAD_RESULT` for either
renderer and checks the estimated memory bound. Raw results are in
`tests/hydra/resources/loading-results-2026-11-15.json`.
`HdWolfiTextureLoadQueueTest` checks the memory bound, oversized requests,
main-thread consumption, serial mode and exception cancellation/join. The
real-stage surface regression checks RGB/RGBA, gray/gray-alpha expansion and
HDR values above one, alongside texture edits and the previous rendering checks.


## Shared deferred engine integration

The completion record is in
[the shared deferred engine acceptance section](VALIDATION-2608.md#shared-deferred-engine-acceptance--2026-11-16).
Both WOLFI and the standalone `Deferred` example use the same engine facade,
material evaluation and deferred passes. WOLFI no longer defines geometry
shaders, graphics pipelines, lighting formulas or GPU texture caches.

The adapter translates versioned scene snapshots into engine-neutral records.
Geometry spans retain immutable source owners without copying mesh arrays.
Camera/light changes retain geometry resources; geometry sharing also survives
instances. Texture/UV-layout changes rebuild only the affected resources. Picking
is an engine geometry query; the adapter maps returned identities to Hydra hits.

The graphics bridge records on WOLFI's queue with its own device dispatch.
Frame completion retains passes, descriptors, render targets, and timestamps.
The owned device enables the Vulkan features required for bindless draws,
indirect draw counts and dynamic rendering.

Settings are exposed through the existing renderer settings interface:

| Setting | Default | Behavior |
| --- | --- | --- |
| `wolfi:enableCulling` | true | GPU frustum culling compacts visible draws per batch |
| `wolfi:enableSSAO` | true | Engine SSAO (horizon scan): ambient occlusion, bent normals and one bounce of screen-space indirect light |
| `wolfi:ssaoDistance` | 1.0 | SSAO search distance in meters |
| `wolfi:enableShadows` | true | Shadow maps for every selected scene light |
| `wolfi:softShadows` | false | Percentage-closer soft shadows sized by each light's `radius`, `width`/`height` or distant `angle`; off uses fixed PCF |
| `wolfi:enableCameraLight` | true | Automatic camera spotlight when there are no visible scene lights |
| `wolfi:domeBackground` | true | Show the active dome light's image behind geometry |
| `wolfi:enableTAA` | false | Temporal anti-aliasing. Jitters the projection per frame, so depth and ID AOVs shift by up to half a pixel; a static camera converges after a few redraws |
| `wolfi:metersPerUnit` | 1.0 | Scene-distance conversion for lighting; set to 0.01 for centimeter coordinates or 0.001 for millimeters |
| `wolfi:primaryLight` | empty string | Preferred scene light path. Remaining slots are filled in scene-ID order |

The engine evaluates up to 16 visible scene lights. When none are available,
the optional camera spotlight uses RGB (5,5,5) and ambient RGB
(0.03,0.12,0.24). Turn off **Automatic camera light** to remove this fallback
when scene lights are disabled in usdview. Emissive materials remain visible.
Hydra's explicit lighting distance setting defaults to meters. The standalone
millimeter example uses .001.

SSAO transforms the world-space G-buffer positions/normals into RH view space,
projects column vectors with the viewport Y convention, and compares closer
geometry against hemisphere samples with a bias. Background is identified by
the G-buffer validity channel. Noise remains stable between frames; the pass
retains sixteen samples, radius/bias and magnitude/contrast settings.
Stock usdview uses the OpenGL viewport presenter with either HgiGL or HgiVulkan.

Engine shaders are installed beside the plugin in `resources/engine-shaders`.
The install component includes the Slang compiler and SPIR-V optimizer runtime.
It does not require shader files beside the usdview executable. The native
`WhazabiEngineRendererTest` uses no USD/Hgi/Hydra APIs and covers rendering,
shared geometry, visible shadowing, effect toggles, picking and resource lifetime.
`UsdviewEngineEffectsTest.py` exercises settings through an actual Hydra host.

Geometry writes six G-buffer channels (four RGBA16F, one RGBA32UI for the
extended material model, RG32F velocity; packing in the engine's
`gbuffer_pack.slang`) followed by primitive and instance IDs, requiring eight
color attachments. World positions are reconstructed from depth. The six
internal channels consume 56 bytes/pixel per frame slot, before allocation
alignment; IDs, depth, AO, shadow maps, and host output are additional.
Selection is a separate overlay.

Materials are MaterialX (see Materials above); meshes without a supported
material use displayColor. Authored tangents are retained; missing tangents are
generated from positions/UVs. Engine shaders and includes
are exclusively `.slang`; the example shader directory remains independent.
