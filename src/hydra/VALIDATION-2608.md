# OpenUSD 26.08 validation — 2026-11-13

## Dependency set

Registry baseline: `fe8e78fac7df2793f9848ed0d27aa59d9c035998`.
The manifest's USD minimum resolves to **26.8#2**, features `core;imaging;vulkan`,
upstream tag `v26.08`, source SHA512
`82f7bb4f77b295be79cd36f591f242276d36c0d589b0fca383344c27e70daf7e29151bf587528bb2fc2b2a8b974387a253993ace3caf5f79ae70f9ebbc71cf1a`.
USD package ABI:
`5461fed663b7a6ba41d917bc7ba7caac664136bae04382aec9f291e84b695a3e`.

Relevant installed versions from the new build's vcpkg status database:

| Package | Version |
| --- | --- |
| usd | 26.8#2 |
| tbb | 2023.2.0 |
| opensubdiv | 3.5.0#3, OpenGL enabled |
| shaderc | 2026.2 |
| vulkan | 2023-12-17 (package wrapper) |
| vulkan-headers | 1.4.363.0 |
| vulkan-loader | 1.4.363.0 |
| vulkan-utility-libraries | 1.4.363.0 |
| vulkan-memory-allocator | 3.5.0 |
| zlib | 1.3.2#3 |

All 51 manifest packages were restored from the local binary cache with manifest
installation enabled. This validates provisioning from the pinned registry and
cached package ABIs, not a rebuild of OpenUSD from source during this run.
The USD package ABI metadata records CMake **4.4.4** for its dependency build.
The renderer was configured and compiled with CMake **4.3.3**, Ninja,
GCC **15.2.0**, C++20, `x64-linux`, Debug, and `BUILD_TESTING=ON`.
Python support is **OFF**. No fabricated Python version or package-check bypass
was used. `pxr_DIR` resolves to
`build-hydra-2608/vcpkg_installed/x64-linux/share/pxr`.
The historical `build-hydra-2605` tree was retained.

## Port patch review

Reviewed the baseline's portfile, feature dependencies, and all six patches:

| Patch | Effect relevant to this integration |
| --- | --- |
| `003-fix-dep.patch` | Uses vcpkg shaderc/Vulkan/VMA instead of requiring a Vulkan SDK; removes bundled VMA implementation and defines it in HgiVulkan's device source. Uses imported OpenImageIO dependencies and Apple framework preference where applicable. |
| `004-fix_cmake_package.patch` | Exports dependency lookups and relocates CMake targets/include paths to the vcpkg package layout. |
| `007-fix_cmake_hgi_interop.patch` | Links the OpenGL Hgi interop backend and rejects an interop build with no GPU backend. |
| `008-fix_clang8_compiler_error.patch` | Removes explicit `noexcept` from defaulted `PcpPrimIndex` move operations. Host and plugin should use the same patched USD package. |
| `009-vcpkg_install_folder_conventions.patch` | Adjusts libraries, resource registries, archives, and RPATHs to platform install directories; plugin discovery depends on this layout. |
| `010-cmake_export_plugin_as_modules.patch` | Builds USD plugins as MODULE targets and exports their install metadata. |

`imaging` enables both Hydra and USD imaging and brings OpenGL/OpenSubdiv;
`vulkan` enables HgiVulkan and its shaderc/VMA dependencies. Python, tests, tools,
examples, tutorials, and unselected optional image/material/render integrations
are disabled by the port. No additional overlay or upstream-source patch was
introduced here. Linux runtime checks below validate the relevant paths; this
review does not establish Windows behavior.

## Results

| Check | Result |
| --- | --- |
| Fresh configure with vcpkg toolchain and manifest install ON | Passed |
| Build `HdWolfiRendererIntegrationTest`, `HdWolfiPluginDiscoveryTest` | Passed |
| `HdWolfiPluginSupportTest`, CPU only | Passed without GPU access |
| `HdWolfiRendererIntegrationTest`, host Vulkan | Passed, actual rendering assertions executed |
| `HdWolfiPluginDiscoveryTest`, host Vulkan | Passed, native renderer created |
| Component install to `/tmp/hdwolfi-stage-2608` | Passed |
| Discovery of staged plugin with host Vulkan | Passed |
| Installed ELF RUNPATH | `$ORIGIN/../../../lib` |

GPU tests emit explicit `PASS` messages. No test skipped in the successful GPU
run. GPU-unavailable returns use CTest's `SKIP_RETURN_CODE=77`; initialization
crashes remain failures.

Loader diagnostics (`LD_DEBUG=libs`) confirmed initialization of
`/tmp/hdwolfi-stage-2608/plugin/usd/hdWolfi/libhdWolfi.so`.
OpenUSD dependencies already linked by the discovery executable resolve from
`build-hydra-2608/vcpkg_installed/x64-linux/debug/lib`; remaining plugin
dependencies, including HgiVulkan, resolve through the stage's `lib` symlink to
that same directory. Standalone `ldd` of the installed plugin resolves OpenUSD
through its stage-relative RUNPATH. No 26.05 or `/usr/local` USD library appeared.
The Vulkan loader in this environment resolves from
`/home/whazabi/vulkan/1.4.321.1/x86_64/lib/libvulkan.so.1`.

CMake warns about the Vulkan loader being available in both host and vcpkg
locations, and about Slang/Vulkan debug/release path ordering for the unrelated
example targets. These Hydra targets and the staged plugin passed with the
loaded libraries recorded above; the example targets were not validated here.

## Separate host upgrade still required

Read-only inspection of `../wolfi_editor` found the older baseline
`39344dff01c5a5a0134caf2624cdd492f05d30ea` and USD minimum 26.5. Its dependency
set is **not yet coordinated** with this plugin. No editor files were modified.

In `src/render/hydra/HydraEngine.cpp`, the next host change must:

- Replace the `HdRendererCreateArgs` struct in `SetRendererPlugin` with one
  `HdRendererCreateArgsSchema`, and use it consistently for default-plugin
  selection, support checking, and renderer creation.
- Rename `GetSceneIndexInputArgs()` to `GetSceneIndexCreateArgs()` and update the
  diagnostic text mentioning the old name. Audit other schema/helper names
  against the installed headers rather than performing a blanket rename.
- Wrap the builder's container at the public `CreateRenderer` boundary.
- Evaluate replacing `_CreateUsdImagingSceneIndices`' deprecated
  `UsdImagingCreateSceneIndices` ownership with `UsdImagingSceneIndex`, preserving
  the editor's overrides, filtering chain, pending updates, and selection.
- Adopt the same USD package/runtime/build configuration before loading this
  plugin, then verify end-to-end host rendering and picking.

`GetOrCreateRendererPlugin` already uses the plugin lifetime handle. No obsolete
`HD_ENABLE_SCENE_INDEX_EMULATION` toggle was found in the inspected editor
source, Makefile, or PowerShell recipe. Broader instancing, real-stage, animated
settings, camera/framing, Windows, and host regression work remains in `plan.md`;
the full migration is not yet verified.

## Native presentation validation — 2026-11-15

Rebuilt the plugin and tests in `build-hydra-2608/usdview/wolfi-build`
against the matching Python-enabled USD 26.08 runtime. All three CTest tests
passed with host GPU access; none skipped. New integration assertions check
presentation disabled without a GL context, ordered AOV-input binding, optional
depth clearing and stale color removal. Sandboxed GPU initialization crashed;
host-device runs passed.

Ran `tests/hydra/UsdviewPresentationTest.py` through `/opt/openusd/26.08/bin/testusdview`
with the build-tree plugin selected directly and the retained
`tests/hydra/resources/viewport-quad.usda` fixture. Blue mesh pixels and resizing
passed. A captured viewport was visually inspected. The runtime's Python Engine
binding does not expose SetEnablePresentation; disabled presentation is therefore
covered in C++, not by this GUI script. Color correction, bounding boxes and
selection-compositing tasks emit the documented unsupported-task warnings.

Installation to `/opt/openusd/26.08` was attempted but `sudo -n` requires
interactive authentication; the globally installed plugin remains unchanged.
The previous installed binary was copied to `/tmp/libhdWolfi-before-presentation.so`.
To install the validated build from the repository root:

```sh
sudo cmake --install build-hydra-2608/usdview/wolfi-build \
  --prefix /opt/openusd/26.08 --config Debug --component HdWolfiPlugin
```

## Native material/light validation — 2026-11-15

Added native material, light and face-subset observers plus an Hgi Preview
Surface shading path. Mesh material bindings, interpolated/indexed UVs and
normals feed textured surface draws. Color, depth and ID draws share the opacity
cutout evaluation. No HdSceneDelegate/HdRenderDelegate implementation or adapter
was introduced. The supported subset and limitations are documented in README.md.

Rebuilt against the Python-enabled USD 26.08 runtime in
`build-hydra-2608/usdview/wolfi-build`. All three native CTest tests passed with
actual Vulkan assertions and no skips. `UsdviewSurfaceTest.py` passed against
`resources/surface.usda`, including inherited bindings, indexed face-varying UVs,
partial face-subset overrides/removal, texture asset edits, shader disconnection,
light intensity/removal, sphere-light transform attenuation, material removal and
opacity cutouts.

The real-stage regression caught the Hio native-format read requirement and
OpenUSD's generic sampled interface for flattened indexed primvars; both were
corrected. The fixture disables usdview's extra camera light to isolate the
explicit scene light. Existing unsupported postprocessing-task warnings remain.

An initial full Bistro run was killed during bulk resource loading. Texture
uploads now submit and collect staging resources incrementally. A subsequent
Bistro smoke test completed with 132 materials, 1,296 meshes and a test ambient
light; a captured viewport was inspected. The final indexed-UV build also completed the lean Bistro smoke test with the
same counts and a visually inspected viewport. A prior repeated-refresh run
hit a three-minute timeout; the lean smoke check uses one refresh and a
five-minute timeout. This does not establish interactive Bistro performance. Texture cache budgeting, incremental surface
resource updates and the performance-plan optimizations remain outstanding.

The rebuilt plugin is in the build-tree bundle; the system installation has not
been replaced by this change. Use the component-install command above after
reviewing the supported feature subset.

## Performance-plan implementation — 2026-11-15

Implemented immutable shared mesh/curve geometry and subset indices, independent
mesh/material/subset/light revisions, cached instance expansion, local-space
surface vertices with model/normal parameters, incremental per-mesh resources,
and one shared light buffer. Removed redundant untextured mesh uploads and the
per-frame vertex-scanning sort. Both integer IDs now share one MRT geometry/depth
pass. Pipeline binding and visibility traversal are shared at pass/frame scope;
intermediate submissions no longer wait on the CPU. One final wait preserves
host/readback readiness. Explicit priming clears color, depth and both IDs.

Prim replacement testing exposed a lifetime issue: a new object could register
before the old object's destructor removed the same path. Session registration
tokens now prevent the old object from removing its replacement. This applies to
all renderer-owned primitive classes and retains stable mesh IDs through resync.

Both Debug (`usdview/wolfi-build`) and RelWithDebInfo (`usdview/wolfi-perf`)
built successfully and passed all four CTest tests with no skips. GPU assertions
ran on the host Vulkan device. Added/extended coverage includes concurrent
snapshots and old-snapshot lifetime, camera/transform/selection/visibility/settings
changes without vertex uploads, a single changed geometry upload, instance
transform/mask changes and positive instance IDs, nearest-surface color/ID
ordering, replacement ownership, curve buffer retention, resize/picking and full
empty-scene depth/ID clears. Real USD material/light/texture edits and viewport
presentation/resize tests also passed, including upload-count assertions.

The optimized target uses `-O2 -g -DNDEBUG` while retaining the same host USD
libraries. Linux imported-config mapping is `DEBUG;RELEASE;` (including the empty
configuration fallback for configuration-independent targets). `ldd` with the
host runtime environment resolved USD to `/opt/openusd/26.08/lib`.

Controlled textured Bistro benchmark: 1,296 meshes, 132 materials, 597×540,
camera light disabled, constant dome intensity 0.8, three stationary then three
one-degree camera-tumble samples. The pre-change material-enabled Debug plugin
measured 10,721.9 ms moving median. The optimized Debug candidate measured
20.0 ms; final RelWithDebInfo measured 17.9 ms (19.2 / 17.9 / 12.5 ms samples).
Camera motion caused no vertex, material parameter or descriptor binding rebuilds
(counters remained 1,591 each). Final snapshot/sync/draw CPU durations were
0.233 / 0.0007 / 8.34 ms; draw includes the final wait. Startup to callback took
60.5 seconds separately. Initial stationary samples include settling outliers;
these short wall-clock samples are not GPU timestamps or a sustained FPS promise.
The final captured viewport was visually inspected.

Raw results and caveats are retained in
`tests/hydra/resources/performance-results-2026-11-15.json`, with a reproducible
`UsdviewPerformanceTest.py`. Later sections record completed loading work;
texture budgeting remains a future opportunity. Indirect draw batching has since
landed with the engine's deferred renderer (GPU-culled `vkCmdDrawIndexedIndirectCount`
per material bin). Existing
material, lighting and postprocessing feature limits remain unchanged.

The system plugin has not been replaced. To install the validated optimized
bundle from the repository root:

```sh
sudo cmake --install build-hydra-2608/usdview/wolfi-perf \
  --prefix /opt/openusd/26.08 --config RelWithDebInfo --component HdWolfiPlugin
```


## Texture-loading diagnosis and fix — 2026-11-15

Instrumented optimized WOLFI startup and compared Storm through the same USD
26.08 Vulkan runtime and Bistro stage. Baseline startup was 60,440 ms: image
read/decode summed 35,998 ms, conversion/preparation 12,107 ms and GPU texture
creation/upload 3,535 ms. The serial loader also converted every byte image to
float RGBA and back. Storm's texture registry uses parallel loading and its
image conversion path avoids this unnecessary round trip.

Added direct byte reads/expansion and bounded four-request parallel CPU decoding
through OpenUSD Work, with resolver context propagation. Hgi creation/upload and
cache changes stay on the main thread. Full-resolution/HDR data and the validated
bounded staging behavior are retained; no legacy delegate implementation was
introduced. Cache hits and unbound materials do not trigger decode work.

New startup was 26,305 ms versus Storm's 23,621 ms. Elapsed parallel decode batches
were 14,229 ms, summed conversion 1,310 ms and creation/upload 3,576 ms. Summed
parallel read tasks were 40,708 ms and overlap; they are not elapsed startup time.
Both WOLFI runs uploaded exactly 5,503,109,212 bytes in 409 cache entries. These
are single runs with uncontrolled OS/driver caches, not cold-cache benchmarks.
Raw results and `UsdviewLoadingTest.py` are retained under tests/hydra.

All four native CTest tests passed in both Debug and RelWithDebInfo without
skips. The real USD surface
regression passed with additional RGB, grayscale, gray/alpha and HDR assets,
including an HDR-above-one assertion and alpha cutouts, as well as live edits,
material subsets, light attenuation and resource-retention checks. The optimized
bundle is rebuilt; installing it into the system runtime remains a separate step
using the component-install command above.


## Overlapped texture loading — 2026-11-15

The four-request loader synchronized after each batch and stopped decoding while
main-thread Hgi uploads ran. Replaced that barrier with a bounded completion
queue: up to eight CPU decoders, capped by the host Work limit minus the calling
thread, overlap with main-thread uploads. A host limit of one retains serial
operation. Header-based reservations estimate output plus native/decompress
scratch and cover active decodes and completed results until upload finishes.
The budget is 512 MiB, with a single oversized request allowed to run alone;
it is not a bound on process RSS, plugin scratch or persistent GPU textures.
Resolver contexts and Python GIL release are preserved. Worker and consumer
exceptions cancel waiting workers and join every thread before unwinding.

Final optimized Bistro startup was **13,811 ms**, compared with 26,305 ms for
the batch loader and the earlier Storm measurement of 23,621 ms. The texture
pipeline took 5,808 ms, including 4,116 ms of main-thread creation/upload that
overlapped decoding. Eight workers reached 503,654,484 estimated working bytes
(480 MiB). All 409 cache entries and 5,503,109,212 uploaded bytes were retained.
Raw measurements are appended as `wolfi_pipelined` in the loading-results JSON;
OS/driver caches remain uncontrolled, so these are local single-run comparisons.
Storm's load-then-commit sequence can show a burst of GPU allocation; that graph
is not a substitute for measuring startup through the first rendered frame.

All five native CTest tests passed in Debug and RelWithDebInfo without skips.
The new CPU queue test checks bounded reservations, oversized requests, calling-
thread commits, serial execution, decode exceptions and consumer exceptions.
The real usdview surface regression passed in normal and `--numThreads 1` modes,
including RGB/RGBA/gray/gray-alpha/HDR loading, alpha cutouts, authored material
and light edits, face subsets and resource retention. Both workspace bundles
are rebuilt; the system installation has not been replaced.


## Shared deferred engine acceptance — 2026-11-16

Completed the shared deferred engine integration.
Hydra and the standalone deferred example use the same engine renderer and
passes. The bridge borrows the host Vulkan device/queue and Hgi-owned outputs;
completion ownership protects descriptors, samplers, query pools and image/buffer
resources. VMA public and C++ implementation symbols are local to the plugin,
and static engine/dependency symbols are excluded from its exported namespace.
The native engine regression requires no USD/Hgi/Hydra APIs and verifies actual
shadowing, selective material updates, geometry sharing and destruction before
submission, in addition to render/clear/picking/effect behavior.

All six CTest tests pass in Debug and optimized builds without skips. The engine
`--validate` run enables GPU-assisted and synchronization validation and reports
no validation errors or synchronization hazards (the layer emits internal
feature-adjustment warnings). Real usdview material/HDR/cutout, effect settings,
presentation/resize and single-thread regressions pass. A component install into
`/tmp/wolfi-engine-install` passes the effect regression with cwd `/tmp`, loading
packaged shaders and runtime. `/opt/openusd/26.08` is unchanged.

Three fresh alternating baseline/final Bistro runs use the same runtime, stage,
viewport and dome lighting. Median startup is 14.39 → 12.15 s; moving viewport
updates are 18.72 → 13.19 ms. These are UI wall-clock durations, with GPU
pass timestamps reported separately. Texture bytes/count and full resolution are
unchanged; cache/power state is uncontrolled. Both acceptance thresholds pass.
See [raw results](../../tests/hydra/resources/engine-integration-results-2026-11-16.json)
and [acceptance logs](../../tests/hydra/resources/engine-integration-validation-2026-11-16.txt).

## Slang-only reference shader migration — 2026-11-16

**Visual acceptance reopened:** subsequent usdview Bistro investigation reproduced
severe clipping and loss of dome lighting. The mechanical/numerical results below
remain valid, but do not establish Bistro appearance correctness. See the
[lighting investigation](../../tests/hydra/resources/bistro-lighting-investigation-2026-11-16.md).

The shared engine now compiles only Slang modules derived from the unchanged mesh
examples. Its six G-buffer channels plus two integer IDs require eight fragment
outputs. Materials use the reference gray fallback, opaque rendering, combined
metallic/roughness channels and tangent-space normals; constant diffuse/emissive,
texture scale/bias and cutouts are intentionally ignored. Lighting evaluates one
selected positional light or the camera spotlight; directional/dome lights do not
contribute. SSAO and shadows remain disabled by default. This supersedes the older
material/light behavior recorded above.

All ten CTest tests pass in Debug and RelWithDebInfo. Four native GPU tests pass
GPU-assisted/synchronization validation with no errors or hazards. Numerical
fixtures cover G-buffer/normal/velocity/ID outputs, spotlight equations, fractional
PCF and controlled SSAO; reflection checks compile all fourteen entry points.
Five-workgroup culling and odd/1D/multilevel depth pyramids pass, including repeated
dispatch/regeneration. Existing layer feature-adjustment warnings remain.

Real usdview material tests pass normally and with one worker. Settings, invalid
light fallback, presentation, picking and resize pass; staged installed settings
and presentation/picking/resize pass from `/tmp`. Both host pick-task types use
the engine geometric picker, with double-precision near/interior ray unprojection
and correct host-to-engine depth conversion. The installed bundle contains both
Slang compiler and SPIR-V optimizer libraries and removes obsolete GLSL assets.
All 25 example shader hashes remain unchanged.

One Bistro run measured 10.50 s to callback and 13.63 ms median moving-frame wall
time. G-buffer storage rises from 40 to 56 bytes/pixel/slot: 11.72 MiB extra for
two 800×480 targets. Texture uploads now total 278 / 3.708 GB under the intentional
reference contract. Cache/power state and the changed texture set prevent a
controlled comparison with the previous integration timings.

See the [completed migration plan](../../slang-shader-migration-plan.md),
[checked acceptance record](../../tests/hydra/resources/slang-migration-validation-2026-11-16.txt)
and [raw measurements](../../tests/hydra/resources/slang-migration-results-2026-11-16.json).
No staging, commits or system installation were performed.

## Lighting/SSAO correction — 2026-11-16

Hydra now supplies an explicit `wolfi:metersPerUnit` lighting scale (default 1);
the native millimeter example retains .001. `wolfi:enableCameraLight` exposes the
engine fallback independently from usdview scene-light switches. Disabled lights
preserve ambient/emission without evaluating a potentially degenerate unlit BRDF.

SSAO now transforms world G-buffer positions/normals into RH view space, projects
column vectors with the correct viewport Y mapping, compares closer geometry with
the correct sign/bias, constructs samples in the local hemisphere, identifies
background by validity, and keeps the noise seed stable. Sixteen samples and the
existing radius/bias/contrast/magnitude remain. Perspective and orthographic tests
require contact occlusion, an unoccluded distant plane and invariance under common
scene/camera translations and rotations. The earlier black-flat-plane assertion
was incorrect and has been replaced.

All ten CTest tests pass in Debug and optimized builds. Numerical GPU validation
passes in both configurations without errors/hazards. Normal and single-thread
usdview materials, fallback/settings, picking/resize, and staged `/tmp` installation
tests pass. The controlled Bistro ROI has zero clipped-white pixels; enabling AO
changes 13,066 pixels, and repeating the static view changes zero pixels. This
corrects overexposure and unstable/incorrect AO; it does not restore dome lighting.

The `/opt` component update could not complete because CMake cannot set permissions
on its nobody-owned files and sudo requires interactive authentication. The system
bundle must not be treated as updated/validated. Use
`build-hydra-2608/usdview/usdview-wolfi-lighting-fix` for the corrected build, or finish:

```sh
sudo cmake --install build-hydra-2608/usdview/wolfi-perf \
  --prefix /opt/openusd/26.08 --component HdWolfiPlugin
```

Restart usdview after updating. A pre-update plugin backup is at
`/tmp/wolfi-before-lighting-ssao-fix-2026-11-16.tar.gz`.
See [checked validation](../../tests/hydra/resources/lighting-ssao-fix-validation-2026-11-16.txt)
and [Bistro measurements](../../tests/hydra/resources/bistro-lighting-fix-2026-11-16.json).
No staging or commits performed; original example shaders remain unchanged.

## WOLFI-owned device and shared viewport images

The Linux acceptance run used the stock Python-enabled OpenUSD 26.08 binaries,
an RTX 4090 Laptop GPU, and NVIDIA driver 615.71.09. The staged WOLFI plugin
was selected through its resource directory. The viewport regression covered
default Hgi, HgiVulkan, forced GPU-copy, forced staging, picking, resizing, and
a switch from WOLFI to Storm and back. The native suite includes AOV rendering
and readback with no host Hgi. The GPU feature check exposed a requirement for
`drawIndirectFirstInstance` in the owned device's bindless path.

Bistro used the same scene, camera sequence, and 597 × 540 viewport for each
run. The figures are elapsed viewport update times in milliseconds, with 60
samples per phase. The previously installed plugin is a historical comparison
whose shader and device configuration differ from the new plugin. The forced
staging and direct runs use the same new build.

| Presentation | Static median | Static p95 | Moving median | Moving p95 |
| --- | ---: | ---: | ---: | ---: |
| WOLFI-owned device, direct sharing | 5.02 | 15.49 | 4.83 | 14.62 |
| WOLFI-owned device, forced staging | 5.97 | 14.27 | 5.98 | 6.38 |
| Previously installed plugin, host HgiVulkan | 4.87 | 13.15 | 5.07 | 5.47 |

In the direct-sharing Nsight Systems capture, the steady-state segment covered
24 viewport frames. The trace showed 48 GL semaphore waits and 48 GL semaphore
signals, with zero Vulkan fence waits or GL texture uploads in that segment.
WOLFI's presentation counters reported zero GPU image transfers and zero
staging transfers. The viewport still performed its normal OpenGL drawing and
framebuffer blits. These sample timings establish observed handoff behavior on
the tested machine, with mixed frame-time results against the historical build.

## Owned Vulkan presentation acceptance — 2026-11-26

The updated plugin was staged separately and exercised with stock, Python-enabled
OpenUSD 26.08 on Linux, an RTX 4090 Laptop GPU, and NVIDIA driver 615.71.09.
All 14 native tests passed. A second OpenUSD 26.08 build with Vulkan disabled
passed plugin discovery, headless drawing and readback, and the native OpenGL
presentation and context recreation test.

- Stock `testusdview` passed with OpenGL and Vulkan host Hgi. Direct sharing,
  GPU-copy, and staging all preserved foreground and background depth in the
  viewport overlay test. Picking, repeated resize, import reuse, renderer
  switching, materials, and renderer settings passed.
- Vulkan synchronization validation reported no errors in the presentation
  runs, including GL context recreation and teardown and injected external
  memory import, semaphore wait, and semaphore signal failures. The failed
  import test checked that open file descriptors stayed bounded across resizes.
  The native test also checked GL state restoration and actual color data from
  `UsdImagingGLEngine::GetAovTexture()` after context replacement. Presenting the
  same frame to two framebuffers passed in direct and staging modes and reused
  the existing staging upload.
- The headless suite covered omitted AOVs and offscreen rendering without
  presentation work. The command queue wrapped while the oldest fence was
  pending in the native run. The dynamic-rendering comparison used identical
  draws with legacy and dynamic render passes and read back byte-identical
  color, depth, and integer ID images after clear, load, and depth testing.

The Nsight Systems trace measured 24 static and 24 moving frames after warmup.
Each interval had 48 GL semaphore waits and 48 signals across color and depth.
The trace showed no presentation copies, CPU readbacks, GL uploads, new imports,
or blocking Vulkan fence or GL client waits. OpenGL continued to draw, blit the
viewport framebuffer, and swap the window buffers.

Bistro used the same RelWithDebInfo build, scene, renderer settings, and
one-degree camera tumble for direct sharing and forced staging. The table shows
median and p95 viewport update time in milliseconds from 90 samples per phase.
Setup, shader compilation, asset upload, and screenshot capture were outside
the measured intervals.

| Viewport | Presentation | Static median / p95 | Moving median / p95 | Staged outputs |
| --- | --- | ---: | ---: | ---: |
| 597 × 540 | Direct | 4.17 / 4.45 | 4.12 / 4.42 | 0 |
| 597 × 540 | Forced staging | 6.06 / 6.73 | 6.70 / 7.38 | 360 |
| 800 × 480 | Direct | 4.14 / 4.66 | 4.14 / 4.42 | 0 |
| 800 × 480 | Forced staging | 6.04 / 6.81 | 6.08 / 6.41 | 360 |

The Debug build from `f23bf58` provides a baseline for the handoff hardening
with the same rendering source and settings. At 597 × 540, static median/p95
was 5.63/5.91 ms before and 5.95/6.43 ms after. Moving median/p95 was 6.01/6.52 ms
before and 6.18/6.42 ms after. The older borrowed-device build used different
shaders, so it remains a historical comparison. The same-build staging baseline
isolates the cost of the pixel transfer.

[Raw Bistro samples and API trace counts](../../tests/hydra/resources/owned-vulkan-results-2026-11-26.json)
