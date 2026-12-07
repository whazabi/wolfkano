# MaterialX support for HdWolfi: full Slang code generation and an extended G-buffer

## Context

HdWolfi supports only UsdPreviewSurface today.
- `HdWolfiMaterial::_Sync` in `src/hydra/SurfacePrims.cpp:106` copies six fixed texture slots into a 64-byte `Material` record (`src/engine/MeshData.h:38` and `common.slang:69`).
- One shared G-buffer shader, `gbuffer.slang:92`, reads that record and lights everything with a metal/rough GGX model (`lighting.slang`).
- The README states plainly that MaterialX is not implemented, and the USD build in vcpkg has `PXR_ENABLE_MATERIALX_SUPPORT` turned off.

**Goal:** render MaterialX networks faithfully.
- Every material graph gets generated Slang code.
- The material model gains a coat, specular color and IOR, sheen, and approximate transmission.

**Decisions:**
- Full code generation instead of mapping material inputs onto fixed parameters.
- An extended G-buffer.
- **One material path:** MaterialX, UsdPreviewSurface and glTF all become MaterialX documents.

## Implementation status

Branch: `materialX`. Updated 2026-12-03.

| Milestone | Status |
|---|---|
| M0 – Toolchain | Done on Linux (Windows not checked). All 19 tests pass |
| M1 – Engine infrastructure | Done on Linux: source compilation, `layoutFrom`, pipeline cache, sampler table, mips, `file\|format` texture key, `MaterialHeader` records and binned draws/culling, all tested. Prefetch over material textures moves to M4/M5 |
| M2 – G-buffer repack and BSDF | Done on Linux: positions reconstructed from depth, G-buffer repacked, `bsdf.slang` (coat, sheen, specular color, thin-walled transmission, energy compensation) with a GPU-computed lookup table; white furnace, lookup table and CPU coat/sheen/transmission references tested. All 20 tests pass |
| M3 – Code-generation library | Done on Linux: `genwolfi` (a GenSlang subclass) generates a pattern-graph module per graph shape with every value in the material record; the 10 MaterialX examples and Wolfi's fixtures compile as G-buffer modules; key stability, parameter values, texture bindings and a GPU layout round trip tested. All 21 tests pass |
| M4 – Runtime integration | Done on Linux: scene materials carry MaterialX documents; the renderer generates them in Sync, compiles shaders on worker threads, and draws each bin with its own pipeline once ready (the default shader draws the header constants until then); glTF materials become `gltf_pbr` documents. All 22 tests pass |
| M5 – Hydra | Done on Linux: hdWolfi asks for `mtlx` networks, converts them (and UsdPreviewSurface networks) with hdMtlx, and the engine draws them with generated shaders; renders stay unconverged while shaders compile. All 23 tests pass, and in a rebuilt MaterialX-enabled usdview (`tools/build-usdview-host.sh`) so do `UsdviewSurfaceTest` and `UsdviewBistroMaterialTest`; Bistro's 132 materials generate into 2 shaders, without hdMtlx warnings |
| M6 – Extras | Done: masked shadows, direct-light transmission, coat normal maps, the on-disk SPIR-V cache, hot reload of material shaders and UDIM textures. After M6: seeing geometry through transmission and solid refraction. Open: reloading the fixed passes |

### M0 log
- **Verified:** MaterialX 1.39.5 contains `source/MaterialXGenSlang`, and `MATERIALX_BUILD_GEN_SLANG` defaults to ON. The genslang target is defined in `libraries/targets/genslangl.mtlx` (that is the real file name) as `<targetdef name="genslang" inherit="genglsl"/>`. Most genslang implementations reuse the genglsl sources (`file="../genglsl/..."`). The vcpkg port's SHA512 matches the upstream v1.39.5 tarball.
- **Done:**
  - `vcpkg-overlays/ports/materialx` (port-version 1): `slang-generator` feature, MSL off, stdlib installed to `share/materialx/libraries`.
  - `vcpkg-overlays/triplets/x64-linux.cmake`: MaterialX dynamic. Windows needs no override, since x64-windows is already dynamic.
  - `vcpkg-configuration.json` registers both overrides.
  - `vcpkg.json`: `materialx[slang-generator]` and `usd[materialx]`.
  - Top-level `CMakeLists.txt`: `find_package(MaterialX)`, and configure fails if `hdMtlx` or `MaterialXGenSlang` is missing.
  - New library `whazabi_material` (`src/engine/material/`, namespace `whzengine::material`), excluded from the `whazabi_engine` glob: `MaterialLibrary::Load(root)` and `Configure(GenContext&)`, which sets the search paths, default color management, units in meters, and metadata.
  - `mtlx/wolfi_defs.mtlx` declares `genwolfi` (inherits genslang).
  - Library root layout `<root>/libraries` + `<root>/wolfi`, staged by `whazabi_material_library_target()`. The plugin bundle and install use `resources/materialx/`.
  - Test `WhazabiMaterialXToolchainTest` (CPU only). It checks node definitions and targets, generates stock GenSlang code for 10 example materials (`tests/hydra/resources/mtlx/examples`, copied from MaterialX 1.39.5), and compiles the vertex and fragment stages to SPIR-V. Generated sources are dumped to `build/tests/hydra/materialx-generated`.
- **Result (2026-12-03):** the toolchain test, built by hand against the newly installed shared MaterialX 1.39.5, passes. All 10 examples (standard_surface brass/marble/wood/greysphere/carpaint, open_pbr aluminum/carpaint/velvet, gltf_pbr boombox, UsdPreviewSurface brass) generate with stock GenSlang, and both stages compile to SPIR-V 1.3 with Slang 2026.22. **The GenSlang maturity risk (risk 1) is cleared for these examples.** The node definition is named `ND_surface_unlit`, not `ND_surface_unlit_surfaceshader`.
- **CMake build and tests (2026-12-03):** `usd[materialx]` was rebuilt (`libusd_hdMtlx.so`), and configure and build pass. `WhazabiMaterialXToolchainTest` and `WhazabiShaderCompilerTest` pass, as do all engine tests and the CPU Hydra tests.
- **Fixed along the way: release and debug USD loaded together in Debug builds.** vcpkg's `shader-slang` exports only a Release configuration, although identical prebuilt files are installed in `debug/lib`. Debug targets therefore needed `lib/` (Slang) and `debug/lib/` (USD) in their run path with no safe order. `hdWolfi` got `lib/` first, so `HdWolfiPluginDiscoveryTest` loaded release `libusd_hgiVulkan` next to the debug one and aborted (`multiple debug symbol definitions for HGIVULKAN_DUMP_DEVICE_MEMORY_PROPERTIES`). The top-level `CMakeLists.txt` now gives the Slang targets their `debug/lib` location (`IMPORTED_LOCATION_DEBUG`), which removes the cycle. Discovery passes again.
- **Dark Hydra renders: fixed (2 of 3 tests); pre-existing, not caused by MaterialX.**
  - **Bisect** against the current dependencies: 617b896 and beb24af pass; b117474 is the first buildable failing commit (ae33f94 and 6fba6eb don't build).
  - **Real cause:** a draw without a usable material got no material record (`materialId = -1`), and `gbuffer.slang` then used **metallic 1, roughness 1** and 0.5 gray. Such meshes rendered as rough metal with no diffuse response. Only the ambient fill, which ignores metallic, made them visible. 6fba6eb ("fix environment lighting") lowered the default `ambientColor` (`RenderScene.h:88`) from `(.03,.12,.24)` to `(.0072,.0085,.0134)`, which exposed it.
  - **Fix (the user chose to fix this and to use `displayColor`):**
    - `PlanSurfaceBatches` gives **every draw a material record**. `BatchSource::supported` is replaced by `baseColor`, and the roughness default is 0.5.
    - `Renderer` sets the base color to the material's `diffuse`, or the mesh's `displayColor` when there is no supported material (UsdPreviewSurface fallbacks: metallic 0, roughness 0.5). `baseColor` is part of the batch-rebuild comparison.
    - `gbuffer.slang` multiplies the base-color texture by `MaterialData.basecolor` (glTF `baseColorFactor` semantics; Hydra sends 1 for connected UsdPreviewSurface inputs). The `-1` fallback values are kept because the shader reference fixture pins them.
    - Constant diffuse colors therefore reach the GPU for the first time. READMEs and the `SurfaceMaterial` comment are updated.
  - **Tests:**
    - `WhazabiSurfaceBatchTest` checks per-draw records, base color and factors.
    - `WhazabiEngineRendererTest`: the reference material's diffuse is 0.5 gray and textured test materials use diffuse 1. Its 17 unlabelled `return 1` checks now report their line (`Fail(__LINE__)`).
    - `HdWolfiRendererIntegrationTest` and `HdWolfiHeadlessTest` pass again, as does the Y-up half of `HdWolfiPresentationContextTest`.
  - **`HdWolfiPresentationContextTest`, Z-up stage: fixed. It was a test bug, not an up-axis bug.**
    - Swapping the stage order showed the failure followed the second GL context generation, not the Z-up stage: Z-up passed first, Y-up failed second.
    - `UsdImagingGLEngine` (USD 26.08 `engine.cpp`, `_isPopulated`) calls `SetStage` only on its first render and ignores later `Render(root)` stages. The test reused one engine for both stages, so since 9640a8f the "Z-up" check re-rendered the **Y-up** quad, seen edge-on from below. The old bright ambient lifted that grazing surface over the threshold of 20.
    - The test now keeps one engine per stage. The Y-up engine is created in generation 0 and reused in generation 2, so context-replacement coverage is kept; teardown is unchanged (context first, then engines).
    - The plugin has no up-axis handling of its own, and the Z-up stage renders correctly.
- **Still to do for M0:** Windows check (`make.ps1`).
- **Build note:** the first rebuild of `usd[materialx]` was killed by the kernel OOM killer. vcpkg ran 32 parallel jobs (`VCPKG_MAX_CONCURRENCY` = nproc), and debug USD units use 2–3.5 GB each, on 62 GB RAM. Rebuild with `VCPKG_MAX_CONCURRENCY=12 make configure`. The `Makefile` now caps it automatically at `min(JOBS, (MemTotal - 8 GB) / 4 GB)` (13 on this machine), tunable with `VCPKG_MEM_PER_JOB_MB` / `VCPKG_MEM_RESERVE_MB`.
- **Finding for M3:** GenSlang passes textures as `struct SamplerTexture2D { Texture2D tex; SamplerState sampler; }`, read through GLSL-style `texture`/`textureLod`/`textureGrad`/`textureSize` helpers (`libraries/stdlib/genslang/lib/mx_texture.slang`). Uniforms are emitted into `cbuffer pixelCB`. For bindless access, `genwolfi` should replace `SamplerTexture2D` with `{ int image; int sampler; }` plus the same helpers over `BindlessImage2D[]`/`BindlessSampler[]`, instead of inventing a new `WolfiTexture` type. Stock pixel shaders are 80–113 KB of source, mostly the BSDF and lighting code that genwolfi omits.
- **Deviations from the plan:**
  - `hdWolfi` does **not** link `hdMtlx` yet, and the MaterialX runtime libraries are not installed with the plugin yet. Both move to the milestone that first uses them (M4 for runtime libraries, M5 for hdMtlx).
  - The resource folder is `resources/materialx/{libraries,wolfi}` rather than `mtlx-libraries` / `mtlx-wolfi`.
- **Open decision for M5:** the usdview install at `/opt/openusd/26.08` was built **without MaterialX** (it has no `libusd_hdMtlx`). Linking `hdMtlx` into hdWolfi would stop the plugin from loading there. Options:
  - (a) Rebuild that USD with MaterialX.
  - (b) Write our own `HdMaterialNetworkInterface` → `mx::Document` conversion, a few hundred lines modelled on hdMtlx, so hdWolfi needs only MaterialX, which it ships itself.

  (b) also removes the duplicate-MaterialX risk. Networks authored inline (`outputs:mtlx:surface`) reach Hydra without usdMtlx; `.mtlx` file references still need a host USD with usdMtlx.

### M1 log
- **Done and tested** (`WhazabiShaderCompilerTest` passes; the engine shader tests pass through the refactored `ShaderModule`):
  - `src/core/ShaderCompiler.h/.cpp`:
    - `createSlangSession()` and `linkSlangEntryPoint()`: one copy of the session options and link steps, shared by the file and source paths.
    - `ShaderCompiler`: owns its own global session and needs no Vulkan; one per compile thread. Each `compile()` uses a fresh session, so module names never collide and no stale cached module comes back.
  - `ShaderModule` has a constructor from SPIR-V words, and `Context::createShaderModule(span<const uint32_t>, ...)`.
  - `Context::createShaderModule(path)` now uses `createSlangSession`, with unchanged options.
  - Test `WhazabiShaderCompilerTest` (CPU only) covers `#include "common.slang"`, a reused module name with new source, labelled errors, and four threads.
- **Pipelines, done and tested** (commit e6a16eb, `WhazabiPipelineTest`):
  - `GraphicsPipelineDescriptor::layoutFrom` borrows another pipeline's layout and keeps it alive; combining it with `sets` or `pushConstants` throws `std::invalid_argument`.
  - `Context` owns a `VkPipelineCache` used by every graphics and compute pipeline. `loadPipelineCache(path)` checks the header (size, version, vendor, device, UUID) and ignores foreign or missing files; `savePipelineCache(path)` writes a temporary file and renames it. Nothing calls load/save yet: the renderer will once the material shader cache exists (M4).
- **Samplers and textures, done and tested** (`EngineRendererTest`; golden images unchanged):
  - `src/engine/SamplerTable.h`: 32 samplers, `index = (u * 4 + v) * 2 + filter`, address modes repeat/clamp/mirror/border, filter linear/nearest, all with `maxLod = VK_LOD_CLAMP_NONE`. `common.slang` mirrors it (`samplerIndex()`, `SAMPLER_*`); `BindlessSampler` is now a fixed array of 32.
  - Set 2 is allocated and written once per `BindlessDescriptors` and shared by all batches. The device check requires 32 samplers per stage and per set.
  - Finding: before this change the per-texture samplers (wrap modes) were created but never bound; every draw sampled with the default image's repeat sampler. `gbuffer.slang` still uses repeat/repeat/linear until `MaterialHeader` carries per-texture sampler indices, so the behavior is unchanged.
  - Uploads generate a full mip chain by blits (`Texture::generateMips`) when the format supports blit src/dst and linear filtering, otherwise one level. `ImageBarrier` now covers all mip levels. Stat `textureMipLevels`.
  - The texture cache key is `file|srgb` or `file|linear` (plus slot and fallback for constant images); wrap modes no longer cause a reload.
  - Tests: a wrap-only change does not reload, and a 16×8 upload has 5 levels.
- **Material records and bins, done and tested** (`SurfaceBatchTest`, `EngineCullingTest`, `EngineShaderReferenceTest`, `SlangShaderInterfaceTest`, `EngineRendererTest` also under `--validate`; golden images unchanged):
  - `MeshData.h`/`common.slang`: `MaterialHeader` (64 B: baseColor+opacity, emission+metallic, roughness, flags, shaderKey low bits, paramOffset, 16 B reserved) and `DefaultMaterialParams` (4 texture indices, 4 sampler-table indices). `materialIndex = recordOffset / 16`.
  - New 32-byte `SurfaceDrawCommand` (`meshIndex`, `materialIndex`, `bin`). Deviation: the old 28-byte `IndirectDrawAndMeshData` and `Material` stay for the mesh examples, and MeshGPUCull now stages the examples' own copy of the old `culling.slang`.
  - `SurfaceBatch.h`: `MaterialRecord` {header, 64-bit `shaderKey`, params bytes, textures as (view, byte offset)}; `BatchSource::material` points to one (null: default constants). The planner writes one record per group per batch (a group's parts share it), patches batch-local texture indices at the given offsets (-1 for a null view), dedups views across materials, respects a new `BatchLimits::materialBytes`, and stable-sorts commands by bin at flush (`binKeys`, `binFirst`). `meshIndex` keeps plan order, so ids, transforms and bounds stay indexed by it.
  - Deviation from "a span of textures and a `MaterialInstance*`": `MaterialRecord` is the engine-side form; M3's `MaterialInstance` will produce one. `DefaultMaterialRecord()` builds the current UsdPreviewSurface/glTF subset; the renderer keeps one per `Group`.
  - Culling: `isVisible(draw.meshId)`; `record(..., binFirst)` writes per-bin counts and first slots with `vkCmdUpdateBuffer` (count buffer = 2 × bins uints) and pushes `{count, binCount}`.
  - Drawing: per bin, `vkCmdDrawIndexedIndirect[Count]` over the bin's range (count at `bin * 4`). The draw index restarts per call, so `gbuffer.slang` gets a 4-byte vertex push constant `GBufferDraw.first` (the G-buffer layout now has a push-constant range; M4 pipelines share it via `layoutFrom`). Shadows still draw every bin in one call.
  - Behavior change: textures now use their wrap modes (sampler index from `wrapS`/`wrapT`), and texture/sampler indexing uses `NonUniformResourceIndex`. Emission without a texture comes from the header (zero today).
  - Bug found and fixed: commit 4aef84e dropped the descriptors' reference to the sampler, so a command buffer recorded by a renderer destroyed before submit referenced destroyed samplers (validation error only with `WhazabiEngineRendererTest --validate`). `BindlessDescriptors` now holds the sampler table.
- **Left for later milestones:** Prefetch still walks `SurfaceMaterial` slots (M4/M5 switch it to the material instance's textures); every material uses bin 0 until M4 compiles material shaders.

### M2 log
- **Depth reconstruction, done and tested** (`EngineShaderReferenceTest`; all other tests unchanged):
  - `frame.slang`: `worldPositionFromDepth(uv, depth)` un-projects through `inverseViewRotationProjection` relative to `frame.camera`; `cameraClearDepth()` / `isBackgroundDepth()` replace the position target's `w == 0` coverage test.
  - The camera depth is rasterized with the TAA-jittered projection, so `Frame.noise.yz` now carries the jitter in NDC (no layout change); reconstruction subtracts it.
  - `lighting.slang` (`shadeDirect`, `shade`, `resolveHorizon`) and `ssao.slang` read camera depth instead of the position target. SSAO binding 0 is now the camera depth (read-only depth layout). The position target is still written and still bound at lighting binding 4, unused, until the repack.
  - Tests: the lighting and SSAO fixtures now pass depth maps plus matching camera matrices (an orthographic camera at (0, 0, 2) whose depth 0.25 is the old fixture plane; the SSAO position grids projected through their cameras), and every earlier expectation still holds. New fixture: the G-buffer rendered through a jittered perspective camera, reconstructed on the GPU through `frame.slang` and compared with the stored position target; it fails without the jitter correction (0.11 off).
  - **Fixed after M6: self-shadowing from reconstruction rounding** (`EngineShadowPrecisionTest`, `EngineShaderReferenceTest`). On the Bistro, with TAA off, whole ground triangles near the point light rendered black. The shadow comparison's bias (2.4e-7 shadow depth) covered shadow-map rounding only; the stored positions it was tuned for matched the shadow map's rasterization, but reconstruction carries the camera depth's float rounding (measured 1e-7 to 3e-6 relative, against a stored fp32 position in a debug build). A visibility comparison (stored against reconstructed position) marked exactly the black triangles. `worldPositionError(uv, depth)` (`frame.slang`) unprojects a depth 4e-6 relative off; `shadeDirect` moves the shadow receiver that far along the geometric normal toward the light (micrometres to a millimetre). TAA's jitter had hidden it. The new test (a large two-triangle ground far from the camera, a point light 1.5 above, no occluders, 256²) darkens 7506 of 42156 lit pixels without the fix and none with it, with PCF and PCSS. The reference fixture's shadow matrix mapped depth to 1 - z with the light above, the opposite of the engine's convention, so the offset moved its receiver away from the light; it now maps depth to z (the sloped and PCSS plane maps flipped with it).
  - Finding: on the 4×4 fixture the stored attribute and the reconstruction differ by about 1e-3 world units, because vertices snap to 1/256 pixel and one pixel spans about 0.4 units there. At real resolutions this is far below a pixel.
- **G-buffer repack, done and tested** (`EngineShaderReferenceTest`, `SlangShaderInterfaceTest`, `EngineRendererTest --validate` clean; lighting unchanged):
  - New `gbuffer_pack.slang`: `GBufferSurface` (every lobe parameter), `defaultGBufferSurface()`, `packGBuffer`/`unpackGBuffer`, `iorToF0`. Layout as in the M2 table, with RT4 = RGBA32_UINT. The position target is gone; memory stays 56 bytes/pixel.
  - Deviation: coat F0 is a unorm16, not a half. `f32tof16` makes Slang declare the Float16 and Int16 capabilities, which the device does not enable (the validation layer reports it).
  - `gbuffer.slang`: `evaluateDefaultMaterial()` fills a `GBufferSurface` from the record (the seam M3's generated code replaces); `shadeGBuffer` adds the opacity dither (screen-space interleaved gradient noise, `discard`) and packs. Opacity comes from the header's base color alpha (1 today), so nothing is cut out yet.
  - `lighting.slang` reads through `loadSurface(pixel)` (nearest samples at the pixel-center UV, as before, so the fixtures' 1×1 inputs keep working); bindings keep their numbers with new names (`gBufferNormals`, `gBufferMaterial`, `gBufferLayers`, `gBufferEmission`). F0 now comes from the surface's dielectric F0 (0.04 by default). SSAO reads both normals from RT1 and lost its RT3 binding (3).
  - Tests: the reference fixtures pass packed texels (C++ mirrors of the octahedral encoding); the G-buffer fixture checks RT0–RT3 and the RT4 defaults; the reconstruction fixture compares with the analytic ray/quad intersection; the interface test checks RT4 is `uint4`.
- **BSDF and lookup table, done and tested** (`EngineShaderReferenceTest`, `SlangShaderInterfaceTest`; `EngineShaderReferenceTest validate` and `EngineRendererTest --validate` clean):
  - New `bsdf.slang`, used by `shadeDirect` and `shade`:
    - Base: GGX with height-correlated Smith visibility and Schlick Fresnel. F0 = lerp(specularWeight · specularF0 · specularColor, specularWeight · baseColor, metallic), F90 = specularWeight.
    - Multiple-scattering compensation 1 + F0 (1/(A+B) − 1) on every specular lobe.
    - Below the dielectric specular: (1 − metallic) · base · (1 − E_spec), split between Lambert diffuse and thin-walled transmission.
    - Sheen: Charlie D with Neubelt V, scaling the base by 1 − max(sheenColor) · E_sheen.
    - Coat: GGX on its own normal and roughness with F90 = 1, scaling everything below by 1 − coatWeight · E_coat.
    - `setupBsdf(surface, V, lut)` computes the per-pixel terms once; `evaluateBsdf(b, L)` serves each light; `evaluateAmbient` combines prefiltered radiance along the base and coat reflections, the probe straight through the surface (transmission), and diffuse radiance (diffuse and sheen).
  - New `BrdfLut` / `brdf_lut.slang`: a 128² RGBA16F table (A, B, sheen albedo) over (NdotV, perceptual roughness), with 4096 Hammersley samples per texel. The renderer computes it in the first recorded frame; lighting binding 14 samples it linearly, clamped. It replaces Karis' analytic `environmentBrdf`. The old Schlick-GGX `geometrySmith` (k from (r+1)/2) is gone.
  - Finding: Charlie with Neubelt visibility reflects more than 1 at grazing views of smooth sheen (2.45 at NdotV 0.04, roughness 0.07). The table clamps the sheen albedo to 1 so the base's scaling stays non-negative.
  - Behavior change: diffuse is now base · (1 − E_spec(F0)) instead of base · (1 − F(VdotH)), and IBL Fresnel comes from the table instead of Karis' roughness-dependent Schlick. The ambient fill light (`frame.ambientCount`) stays material-independent. Transmission sees only the dome probe: without a dome it adds nothing.
  - Tests:
    - CPU port of `bsdf.slang` (`CpuBsdf`) over the GPU table read back. The spotlight and dome references use it; it replaces the old analytic BRDF in `cpuLight` and the dome expectation.
    - Two packed layered surfaces against the port under the spotlight and the dome: coat (tilted normal, F0 0.06), sheen and specular color; and 60 % thin-walled transmission. Breaking the sheen scaling in the shader fails the test.
    - Table texels against a double-precision midpoint integration over light directions: within 5e-3. Exceptions: the smoothest row (checks A + B ≈ 1 and sheen), and one grazing texel whose lobe the grid cannot resolve.
    - White furnace on the GPU: white metal, a white dielectric, and that dielectric under white sheen, coat, or both, at roughness 0.25–1 and NdotV 0.2–0.95. Direct integration of `evaluateBsdf` gives 1 ± 0.012; `evaluateAmbient` in a uniform environment gives 1 ± 1e-4.
  - No golden images exist in ctest, so nothing needed re-baselining.
- **M2 open items:** none. The coat normal map and opacity cutout in shadow pipelines stay in M6.

### M3 log
- **Shader split, done** (all earlier tests unchanged; `EngineRendererTest --validate` clean):
  - `gbuffer.slang` keeps the vertex stage; the fragment stage moved to `gbuffer_material.slang` (`shadeGBuffer`, `fragmentMain`, `fragmentWithPicking`), which calls `wolfiLoadParams(header)`, `wolfiSetVertexData(v)` and `wolfiEvaluate()`.
  - `material_default.slang` implements those three for the default material (header plus four textures); it reproduces the old `evaluateDefaultMaterial` exactly. `gbuffer.slang` includes it, so the fallback pipeline is unchanged.
  - `material_prelude.slang` (`WOLFI_PRELUDE_VERSION 1`) is what generated modules include: `WolfiSurface` (= `GBufferSurface`), `WolfiVertexData`, a bindless `SamplerTexture2D { int image; int sampler; }` with GenSlang's `texture`/`textureLod`/`textureGrad`/`textureSize` helpers (image −1 reads 0), and `wolfiLoad*` helpers for every parameter type.
  - `material_surfaces.slang`: `wolfi_standard_surface`, `wolfi_open_pbr_surface`, `wolfi_gltf_pbr`, `wolfi_usd_preview_surface`, `wolfi_surface_unlit`, `wolfi_mix_surface`, each mapping its node's inputs onto `WolfiSurface` (coat tints base and specular; sheen and fuzz share the sheen lobe; subsurface and transmission tint toward their colors; USD's specular workflow sets specular color with F0 1; unlit is emission only; mix lerps every field).
  - `SamplerIndex.h` holds the Vulkan-free part of `SamplerTable.h`, so the material library computes sampler indices without Vulkan.
- **Generator, done and tested** (`MaterialGeneratorTest`):
  - `WolfiShaderGenerator` (target `genwolfi`, `VERSION 1`) subclasses `mx::SlangShaderGenerator`, overrides `generate` to emit only the pixel stage, and turns lighting off. The surfaceshader type becomes `WolfiSurface`.
  - Every public input is a `static` global (interface SHADER_INTERFACE_COMPLETE) that the generated `wolfiLoadParams` reads from the record at offsets computed on the CPU: 4-byte aligned; floats/ints/bools 4 bytes, vectors 8–16, matrices row by row (36/64), textures 8 (image, sampler). Unsupported types throw.
  - Geometry nodes read `WolfiVertexData` through `wolfiSetVertexData`: world position/normal/tangent/bitangent; texcoord 0/1 and color 0 slots; primvars through a name → slot table (`DefaultPrimvarSlots`: st, uv, UVMap, map1, … → texcoord 0; displayColor, Cd, … → color 0). Unknown primvars read 0 with a warning.
  - Color management happens in the shader (target `lin_rec709`), so textures upload unconverted. Image lookups flip V (`mx_transform_uv_vflip`) because the engine's UV origin is top-left.
  - `MaterialGenerator::Generate` returns a `MaterialInstance`: the shared `MaterialShader` (key, source, layout), the parameter bytes (texture images −1, sampler-table index already written), texture bindings (file, colorspace, sampler from `uaddressmode`/`vaddressmode`/`filtertype` or UsdUVTexture `wrapS`/`wrapT`), primvars and warnings. `GBufferModuleSource` appends `gbuffer_material.slang`.
  - Normalization copies the graph behind the surface shader into a fresh document: flattened out of node graphs, nodes renamed n0, n1, … depth-first over inputs sorted by name, filenames resolved, colorspace and unit kept. `ShaderKey` is FNV-1a 64 over the source, which carries the generator, MaterialX and prelude versions.
  - Tests: all 10 MaterialX examples plus 2 Wolfi fixtures (textured unlit with clamp/mirror/nearest; a mix of standard_surface and open_pbr reading primvar `st` and vertex color) generate and compile for both G-buffer entry points. Key fixtures (`tests/hydra/resources/mtlx/wolfi/keys/`): a renamed, re-valued, flattened, re-ordered brass shares brass's key; brass with one more connection does not; unlit with other sampling and values shares unlit's key with a different sampler index. The three OpenPBR examples share one key. A compute shader appended to each generated module calls its `wolfiLoadParams` and stores every field back; the bytes match the CPU's for all 15 materials.
- **Deviations:**
  - Surface nodes are C++ `ShaderNodeImpl`s that fill a `<function>_inputs` struct by input name and call the Slang function, instead of source implementations: `standard_surface`'s two nodedefs order inputs differently, and named fields make the order irrelevant.
  - There is no separate interface file; `gbuffer_material.slang` is the shared fragment stage.
  - Normalization does not drop unconnected inputs at their defaults: values never reach the source, so they cannot change the key.
  - Texcoord 1 and color 0 have no vertex data yet: texcoord 1 repeats texcoord 0 and color 0 is white until M4 adds the streams.
  - Object-space position and normal are approximated by world space, with a warning (marble uses `positionObject`).
  - Closure nodes (BSDF/EDF/VDF) outside the supported surface shaders make `Generate` throw; M4 draws such materials with the default shader.
  - The masked-shadow entry point stays in M6 with the shadow cutout.
- **Validation:** `EngineRendererTest --validate` is clean with the split shaders. `MaterialGeneratorTest --validate` (new flag) reports no core-validation errors, but `Context` turns on GPU-assisted validation, which instruments the ~20 KB generated modules so heavily that a single round-trip dispatch exceeds the 4 s fence wait and the driver resets the device. Run it without `--validate`.
- **Finding:** Slang warns that `fragmentMain` "implicitly upgrades" the SPIR-V 1.3 profile (sparse residency, min LOD, …) for generated modules and the default material alike. The emitted SPIR-V declares only `Shader`, `RuntimeDescriptorArray` and `ShaderNonUniform`; the list is the capability union of the bindless sampling intrinsics.
- **M3 open items:** none.

### M4 log
- **Scene and renderer API, done** (`EngineMaterialXTest`):
  - `SurfaceMaterial::mtlx` holds a `material::MaterialSource` (document plus element path, `material/MaterialSource.h`). The other `SurfaceMaterial` fields become the stand-in constants. `whazabi_engine` now links `whazabi_material`.
  - `RendererCreateInfo`: `materialLibrary` (library root, loaded on first use), `materialShaderThreads`, `pipelineCachePath` (loaded at creation, saved at destruction), `materialDumpDirectory`. `Renderer::WaitForMaterialShaders()` blocks until queued compiles finish, for offline hosts and tests.
  - Sync generates the instances of the materials in use, once per source object (`materialGenerateMs`, `materialGenerations`, `materialGenerateFailures`), and drops instances of sources that left the scene. Failures print one line and leave the material on the default path.
  - A generated material's record: the instance's parameter block and textures, `shaderKey`, and a header with the `SurfaceMaterial` constants and the new flag `kMaterialFlagGeneratedParams`, which makes `material_default.slang` ignore the block. Textures upload unconverted (`|linear` cache key) and are prefetched from the instance. The mesh UV set is the primvar the instance reads for texcoord 0, else the first mesh set in `DefaultPrimvarSlots`, else `st`.
- **`MaterialShaderCache`, done** (`src/engine/MaterialShaderCache.{h,cpp}`):
  - Key → Pending/Ready/Failed. A `BS::thread_pool` runs Slang (`GBufferModuleSource`, `fragmentWithPicking`) and creates the pipeline on the worker (`DeferredShading::materialPipeline`: `gbuffer.slang`'s vertex stage, `layoutFrom` the G-buffer pipeline). Workers reuse idle `ShaderCompiler`s.
  - Record calls `Collect()` at frame start. Stats: `materialPipelines`, `materialShadersPending`, `materialShadersFailed`, `materialShadersRejected`, `materialShaderCompileMs`, `materialPipelineMs`, `materialInstances`.
  - At most 256 keys; further keys draw with the default pipeline (`materialShadersRefused`).
- **Drawing, done:** each bin binds `Find(binKey)` or the default G-buffer pipeline. Sets and push constants stay bound because the layouts are shared. The frame's lifetime holds every material pipeline it bound. The TAA still-key includes the published-shader count, so a newly compiled shader restarts accumulation.
- **glTF, done:** `GLTFLoader` builds a `gltf_pbr` document per material: `gltf_colorimage` (base color × factor, alpha), `gltf_image` + `separate3` + `multiply` (metallic, roughness, occlusion), `gltf_normalmap`, emissive × factor, sampler wrap/filter, `KHR_texture_transform`, texture coordinate set, and the factors of `KHR_materials_clearcoat`, `_sheen`, `_specular`, `_transmission`, `_volume` (thickness), `_ior` and `_emissive_strength`, plus alpha mode and cutoff. The parser now enables those extensions. Files are image indices, which the loader's provider decodes. The old texture slots stay filled as the fallback when no library is configured.
- **Hosts:** the Hydra adapter passes `resources/materialx` and the plugin install bundles `libMaterialX{Core,Format,GenShader,GenHw,GenSlang}` (checked with `cmake --install`). The `Deferred` example stages and passes its own library. Hydra still sends no MaterialX documents (M5).
- **Tests:** `WhazabiEngineMaterialXTest` (also clean with `--validate`):
  - Five quads under ambient-only light. The first frame draws every quad 0.5 gray (the stand-in); after `WaitForMaterialShaders` they show unlit red, standard_surface green and red (one shared shader), open_pbr with a blue image, and a material whose generation fails stays gray. 4 instances, 3 pipelines, 1 generation failure, 1 texture decode.
  - A value edit regenerates one instance and compiles nothing. Removing the only user of a graph shape releases its pipeline (`Retain`).
  - A glTF fixture (`resources/gltf/emissive_quad.gltf`): white stand-in from the header, then (0, 55, 255) from the compiled shader, which checks the clamp/nearest sampler, the unconverted upload and the shader's sRGB decoding.
  - Typical cost on this machine: 100–260 ms of Slang and 3–60 ms of pipeline creation per shader.
- **Deviations:**
  - No re-sort when a shader finishes: bins are keyed by shader from the start and the draw loop chooses each bin's pipeline, so publishing needs no batch rebuild. The default shader reads only the header for generated records (`kMaterialFlagGeneratedParams`).
  - No refcounts: after each Sync the cache keeps only the keys groups use (`Retain`), and frames keep the pipelines they bound.
  - Generation runs on the host thread in Sync (cached per source); only compiles are asynchronous.
  - Hosts do not set `pipelineCachePath` yet.
  - Geometry still carries one UV set and no vertex color: texcoord 1 repeats texcoord 0 and color 0 is white.
  - glTF extension textures, `KHR_materials_unlit`, anisotropy, iridescence and dispersion are not converted.
- **M4 open items:** none. Hydra documents and removing the old six-slot path are M5.

### M5 log
- **Decision (user, 2026-12-03):** link hdMtlx rather than write our own network conversion. Consequence: hdWolfi needs a host USD built with MaterialX. The usdview at `/opt/openusd/26.08` has no `libusd_hdMtlx`, so the plugin no longer loads there until that USD is rebuilt with MaterialX.
- **Done and tested** (`HdWolfiMaterialXTest`; all 23 tests pass):
  - The plugin advertises the `mtlx` material render context and shader source type (`Plugin.cpp`, `LegacyRenderControl`).
  - New `src/hydra/MaterialNetwork.{h,cpp}`. `HdWolfiConvertMaterial` reads the `mtlx` network, falling back to the universal one, through `HdDataSourceMaterialNetworkInterface`. It then renames UsdPreviewSurface node types to `ND_*`, replaces asset paths by resolved paths, maps USD wrap modes to MaterialX address modes, and calls `HdMtlxCreateMtlxDocumentFromHdMaterialNetworkInterface` against the bundled library (loaded once per process). Finally it sets `colorspace="srgb_texture"` on the textures `sourceColorSpace` asks to decode, since hdMtlx drops that input: `sRGB`, or `auto` when the texture feeds `diffuseColor`, `emissiveColor` or `specularColor`, as the old slot code did.
  - Stand-in constants come from the surface node (authored values, else the nodedef's defaults) for UsdPreviewSurface, standard_surface, open_pbr, gltf_pbr and surface_unlit.
  - `HdWolfiMaterialData` holds `mtlx` instead of six `HdWolfiTextureData` slots; `EngineAdapter` forwards it. The six-slot extraction in `SurfacePrims.cpp` is gone.
  - `HdWolfiRenderer` reports convergence only once `Renderer::MaterialShadersPending()` is false. usdview therefore keeps redrawing, and usdrecord-style hosts wait for the final shaders.
  - `HD_WOLFI_DUMP_SHADERS` dumps each converted `.mtlx` (library elements omitted) and each generated module.
  - The engine adapter passes `resources/materialx` as the engine's library root.
- **Normalization fixes found with Bistro** (`MaterialGenerator.cpp`):
  - Primvar readers defined as node graphs around a `geompropvalue` whose `geomprop` is an interface input (`UsdPrimvarReader_*`) become that `geompropvalue`, with the primvar name as a literal. GenShader cannot bind an interface-driven `geomprop`.
  - Converted networks type an input after its connection (a texture's `color3` into UsdPreviewSurface's `vector3` normal), which matches no nodedef. The normalizer now matches definitions loosely (color and vector types of one size are interchangeable), records the nodedef on the copy, coerces input types, and drops inputs the definition lacks (`sourceColorSpace`).
- **Tests:** `HdWolfiMaterialXTest` renders `tests/hydra/resources/mtlx/hydra/materials.usda` through `UsdImagingCreateSceneIndices` merged with a retained camera, buffers and task:
  - a UsdPreviewSurface with a texture into emission through a primvar reader, plus a raw normal map with scale and bias and a `repeat` wrap;
  - an inline MaterialX `surface_unlit`;
  - an inline `standard_surface` under a white dome;
  - a `surface_unlit` referenced from `yellow_unlit.mtlx` through usdMtlx.

  A frame drawn with stand-ins is not converged. After convergence the colors are exact (blue ±20 for the tilted preview quad), with 4 materials over 3 shaders.
- **Bistro** (`~/3d_stuff/Bistro_USD/Bistro.usdc`, through the same test binary): all 132 materials generate, into **2 shaders** (189 ms of Slang, 39 ms of pipelines). Generation takes 2.4 s on the host thread (~18 ms per material). Checked visually in usdview after the host rebuild (below).
- **Deviations:**
  - The engine's six-slot default path (`ReferenceMaterial`, `SurfaceMaterial::textures`) stays. It serves hosts without a MaterialX library, the glTF fallback and `EngineRendererTest`; Hydra no longer fills it. `TextureBinding` also remains, because the image provider and dome lights use it.
  - `UsdviewSurfaceTest.py` and `UsdviewBistroMaterialTest.py` first ran after the host rebuild below.
  - Material generation is synchronous in Sync. For large scenes it is the dominant material cost; moving it to the compile workers is a candidate for M6.
- **MaterialX-enabled usdview host (2026-12-03):** `tools/build-usdview-host.sh` rebuilds OpenUSD 26.08 the way the `/opt/openusd/26.08` install was built (vcpkg's usd port patches, Debug `-O0 -g1`, Python, usdview, GL and Vulkan) and adds `PXR_ENABLE_MATERIALX_SUPPORT`.
  - It links the renderer's vcpkg tree, so hdMtlx and the plugin share the one shared MaterialX 1.39.5.
  - It reuses the bundled Python 3.12/PySide6 runtime, with a `pyside6-uic` wrapper (CMake otherwise found `~/.local/bin/pyside6-uic`, which runs under the system Python).
  - It then builds and installs the plugin into the same prefix, rewrites run paths relative to it, and writes launchers that set `PXR_MTLX_STDLIB_SEARCH_PATHS`.
  - Installed to `~/opt/openusd/26.08-mtlx` (`/opt` needs root; the prefix is relocatable, so `sudo cp -a` installs it there).
- **usdview results:**
  - `UsdviewSurfaceTest.py` passes. Its assertions described the pre-MaterialX reference contract and were updated:
    - texture scale now applies (HDR 110 → 255);
    - constant colors apply;
    - opacity 0 cuts the surface away (usdview's background shows);
    - gray stays neutral. Its blue-tint expectation was already stale since `6fba6eb` (before M0) replaced the blue ambient color.
  - `UsdviewBistroMaterialTest.py` passes: 132 materials, 2 pipelines, none failed. A captured viewport shows the textured scene.
  - The M5 fixture in usdview renders all four materials as expected.
- **hdMtlx validation warnings fixed:** the first usdview Bistro run printed 669 hdMtlx warnings. `MatchDefinitions` (MaterialNetwork.cpp) now prepares each network before conversion:
  - drops empty parameters (the "Unsupported Parameter Type 'void'" warnings);
  - drops `sourceColorSpace`, which is already applied as the file's colorspace;
  - drops undeclared parameters and connections (UsdPreviewSurface `specular`);
  - clears USD type names, so declared parameters take the definition's type (`float4` scale → `color4`);
  - routes connections whose upstream output type differs from the input through `ND_convert_<from>_<to>` (texture `color3` → `vector3` normal).

  Bistro then prints none. The normalizer's loose matching from M5 remains as a fallback for documents from other sources.
- **Pre-existing, not fixed:** when a `testusdview` script fails, the process segfaults at exit. Python finalization destroys the renderer after Qt closed the X display, and `HdWolfiGLContext::WithCurrent` (`GLContext.cpp:96`, unchanged on this branch) calls GLX on it. Storm exits cleanly in the same case. Passing runs exit normally.
- **M5 open items:** the Windows check (M0). Installing the rebuilt host into `/opt` is the user's step (root).

### M6 log
- **Opacity in shadow maps, done and tested** (`EngineMaterialXTest`, also clean with `--validate`; `SlangShaderInterfaceTest`):
  - `MaterialInstance::masked`: the surface's `opacity` or `geometry_opacity` is connected or below 1, or glTF's `alpha_mode` is connected or not 0; `mix` surfaces check both layers. It sets the header flag `kMaterialFlagShadowMasked`, and batches record per bin whether any record has it (`binMasked`).
  - Each material shader compiles `fragmentWithPicking` and the new `fragmentShadow` from one module load (`ShaderCompiler::compile` with several entry points). `MaterialShaderCache` keeps both pipelines (`FindShadow`). The shadow pipeline pairs `shadowPass.slang`'s new `vertexMasked`, which outputs `FragmentInput`, with `layoutFrom` the shadow pipeline.
  - `fragmentShadow` returns early for records without the flag, so opaque materials sharing the shader stay opaque; flagged records evaluate the material and discard with the G-buffer's dither (`wolfiDitherDiscards`), which PCF filters into partial shadow.
  - Shadow draws: one draw per batch as before, unless a bin is masked and its shadow pipeline is ready; then one draw per bin. The shadow push constants gain the range's first command slot (`ShadowDraw.first`, 80 bytes with Slang's padding), so `vertexMain` indexes draws like the G-buffer pass.
  - Set 0 binding 0 (the camera) is now visible to fragment stages, since material fragment stages read `MVP.view` for the view position.
  - Test: a spot light over a white ground with two occluders of one shader, opacity 1 and 0. The opaque one shadows (0), the cutout does not (66 and 76 against 81 lit). With masked shadows disabled the test fails (0 under the cutout).
  - The default shader's shadows stay opaque.
- **Transmission tuned: lights from behind, done and tested** (`EngineShaderReferenceTest`):
  - Before, thin-walled transmission only saw the dome probe; scene lights behind a surface contributed nothing because `shadeDirect` skipped lights below the shading normal.
  - `evaluateBsdf` now adds, for light from behind, the transmission albedo times a GGX lobe of the base roughness evaluated with the light mirrored to the front (glTF's thin-walled approach), scaled by 1/(A + B) so uniform light from behind passes exactly the transmission albedo. It sits under the sheen and coat like the base. `shadeDirect` keeps such lights when `transmission > 0`. The shadow lookup has no normal offset, so the surface does not shadow its own back light.
  - Tests: the white furnace integrates over the whole sphere and adds a fully transmissive white dielectric and a half-transmissive one under a coat: all 112 cases stay within 0.012 of 1 (without the lobe the transmissive case reflects about 0.05). The CPU port gains the lobe, and a spotlight mirrored behind the transmissive fixture matches it (2.75; 0.05 without the lighting change).
  - Not done: seeing scene geometry through transmissive surfaces (they write depth like opaque ones; that needs a separate transmission pass), refraction for thick transmission, `transmission_extra_roughness`.
- **Coat normal maps, tested** (`EngineMaterialXTest`): nothing was missing. Every surface node already maps its coat normal input, the G-buffer packs it (RT4), and the BSDF and the coat's probe reflection use it; the M2 note referred to the default shader, which has no coat. The new check: two black, non-specular `standard_surface` quads with a smooth coat whose `coat_normal` comes from `image` → `normalmap`, lit and seen from far above. The flat map shows the coat highlight (765, saturated); a map tilted 45° about the tangent shows none (0). One shader serves both.
- **On-disk SPIR-V cache, done and tested** (`EngineMaterialXTest`, `HdWolfiMaterialXTest`):
  - `RendererCreateInfo::shaderCacheDirectory` → `MaterialShaderCache::Options::spirvCacheDirectory`. A worker first looks for `<hash(key, fingerprint)>.spv` (a header with magic, version, key, fingerprint and word counts, then both entry points' SPIR-V); on a miss it compiles and writes the file through a uniquely named temporary file and a rename.
  - `ShaderSourceFingerprint(shaderDirectory)` hashes `spGetBuildTagString()` (new `whzcore::SlangBuildTag`) and the names and contents of every `.slang` file in the shader directory: generated modules include engine shaders, so editing any of them, or updating Slang, changes every file name.
  - Stats `materialSpirvCacheHits` and `materialSpirvCacheWrites`.
  - Hydra: `HdWolfiCacheDirectory()` (`HD_WOLFI_SHADER_CACHE`, else `$XDG_CACHE_HOME/hdwolfi`, `%LOCALAPPDATA%/hdwolfi` or `~/.cache/hdwolfi`; empty or `0` disables) holds `spirv/` and the Vulkan pipeline cache `pipelines.bin`, so hosts now set `pipelineCachePath` too (an M4 open point). The Hydra CTest tests set `HD_WOLFI_SHADER_CACHE` to the build tree.
  - Tests: the engine test's first renderer writes 3 files; a new renderer for the same scene reads its 2 shapes (2 hits, 0 writes, 1 ms instead of ~230 ms) and draws the same colors; after every file is truncated to 10 bytes the next one recompiles and rewrites both. `HdWolfiMaterialXTest` with a warm cache: Slang 325 ms → 1.5 ms, convergence 0.41 s → 0.06 s.
- **Hot reload of material shaders, done and tested** (`EngineMaterialXTest`, also clean with `--validate`):
  - `MaterialShaderCache::Reload()` recomputes `ShaderSourceFingerprint` and, when it changed, queues a compile of every held shader. Entries keep their `MaterialShader` and the generation of their latest compile; `Collect` takes only results of the latest generation, so stale compiles (superseded, or of keys `Retain` dropped) are ignored. Published pipelines keep drawing until replaced. A failed recompile of a ready shader keeps its pipelines, records the error and prints it. Compiles capture the fingerprint they were queued with, so the SPIR-V cache names stay consistent.
  - `Renderer::ReloadMaterialShaders()`, and `RendererCreateInfo::watchShaderSources`: Sync compares the shader directory's `.slang` names, times and sizes at most every 500 ms and calls `Reload` when they differ (which recompiles only if the contents changed). Hydra: `HD_WOLFI_WATCH_SHADERS=1`. A published replacement restarts TAA (the still key counts published shaders).
  - Stats `materialShaderReloads`, `materialShaderReloadFailures`.
  - Test: a renderer watching a copy of the shader directory. Editing `gbuffer_material.slang` to swap emission's red and blue turns the unlit red quad blue after the next Sync, and the green standard_surface stays green. Appending a line that does not compile keeps the blue pipelines (2 failed recompiles kept).
  - Scope: material modules only. The fixed passes (lighting, SSAO, TAA, the default material) keep the shaders they were created with; reloading them would mean recreating passes and per-slot targets.
  - The watch runs in Sync, so Hydra applies edits at the next redraw.
- **Fixed after M6: glass shows the scene behind it and refracts** (`EngineMaterialXTest`, `EngineShaderReferenceTest`, clean with `--validate`). Before, transmissive surfaces were opaque G-buffer surfaces that showed only the dome probe straight through them: black without a dome, and a flat, milky disc with one, because the ambient fill lit the transmitted part like diffuse. Now:
  - `MaterialGenerator` sets `MaterialInstance::transmissive` when `transmission` or `transmission_weight` (of the surface or a mixed one) is connected or above zero; the record gets `kMaterialFlagTransmissive`, and `PlanSurfaceBatches` bins by (shader key, transmissive) (`binTransmissive`). The opaque G-buffer pass skips these bins.
  - After the opaque composite, if any transmissive bin has draws: `sceneColor` is copied to `opaqueColor` (mip chain) and `cameraDepth` to `opaqueDepth`; the transmissive bins draw into the G-buffer and camera depth with their own pipelines (loading the opaque contents, so velocity and picking IDs include them); `transmissiveDepthPass` (shadow vertex stage, camera view-projection, compare less-or-equal from a clear of 1) keeps the farthest transmissive surface; `fragmentTransmission` (lighting.slang, bindings 16–18) shades the pixels where camera depth differs from the opaque depth into `sceneColor` and the output depth.
  - Shading: direct light (`shadeDirect` now also takes a surface), probe reflections without SSAO, the ambient fill only for the untransmitted part (also in `fragmentMain`), and transmitted radiance from `opaqueColor`: straight through for thin-walled surfaces; for solid ones, the view ray is refracted in (IOR from the specular F0), crosses the body (the distance to the farthest transmissive surface, scaled by the cosines and limited by the opaque scene), and leaves through Filament's bent exit normal. A hit off screen, or on an opaque surface in front of the glass, falls back to the probe or the straight view. Roughness picks the mip. Back-facing glass is shaded from the camera's side.
  - `FrameData::viewRotationProjection` (frame.slang `clipFromWorld`, `uvFromClip`) projects the refracted rays.
  - Tests: no dome, no lights, an unlit red ground: clear thin glass shows 245 of the ground's 255 (0 before), green-tinted glass blocks it (0). A solid slab turned 40° over a red/green boundary moves the boundary by 4 columns at IOR 1.5 compared with 1.0. The reference fixture's fill light now leaves out the transmitted part.
  - Limits: one refraction layer (glass behind glass sees only the opaque copy); `transmission_depth`/`transmission_scatter` (volume absorption) and `transmission_extra_roughness` are still ignored, and `transmission_color` tints the surface once; transmissive materials still cast opaque shadows.
- **Fixed after M6: UsdPreviewSurface normals were read in world space** (`EngineMaterialXTest`). UsdPreviewSurface's `normal` input is tangent space (default (0, 0, 1); the stdlib nodegraph decodes it with `normalmap`), but `wolfi_usd_preview_surface` used it as a world-space normal. Every UsdPreviewSurface surface without a normal map therefore shaded as if facing world +Z, and normal maps were misread: on the Bistro, facades stayed dark and a point light only lit what faces up, like a downward spotlight. The prelude (version 3) now has `wolfiGeometry`, the fragment's `WolfiVertexData`, which `gbuffer_material.slang` sets before `wolfiEvaluate`; the surface builds T·x + B·y + N·z from it. Test: two UsdPreviewSurface quads facing +Y, lit and seen from +Y: the default normal is lit (82) and a normal tilted 45° in tangent space dims it (58); before the fix both were black. The earlier tests only used surfaces facing +Z, where both readings agree.
- **UDIM textures, done and tested** (`EngineMaterialXTest`, also clean with `--validate`):
  - A texture file containing `<UDIM>` expands to the tiles 1001–1100 that exist on disk (`GeneratedImages`, also used by Prefetch). The record appends a 100-entry table of batch-local image indices after the parameter block (-1 for missing tiles), each patched like any texture index. The field's image word holds -2 minus the table's distance in words, and its sampler is forced to clamp so filtering stays inside a tile. Stat `materialUdimTextures`.
  - `material_prelude.slang` (version 2, so every shader key changes): `SamplerTexture2D` gains `udim`, the table address; `wolfiLoadTexture` decodes it. `texture`, `textureLod` and `textureGrad` pick the tile from the MaterialX coordinate (bottom-left origin), sample the position within it, and use the continuous coordinates' gradients so seams do not drop to the smallest mip. Outside the 10 × 10 tiles, or for a missing tile, they read zero. Size queries report tile 1001.
  - Fixed on the way: a texture binding without a file pushed no image, so the batch's per-record image list (indexed in parallel with the record's textures) fell out of step for later textures of that material.
  - Hydra: UsdImaging resolves `<UDIM>` asset paths keeping the token, and they reach the engine unchanged.
  - Test: an unlit quad over tiles 1001, 1002, 1011 and 1012 with the first three on disk shows red, green and blue in the matching quadrants and black for the missing one.
  - Not done: seams are not filtered across tiles (clamping shows a faint edge at magnification), and tiles load at Sync without a per-tile budget.

## Architecture in one paragraph

Each material becomes a normalized MaterialX document. A `genwolfi` target, which inherits `genslang`, generates only the **pattern graph** (the nodes that compute the surface's inputs). It ends in hand-written surface-node implementations that fill a `WolfiSurface` struct. The generated code contains no lighting or BSDF code.

**Values are not baked into the code.** All of them, texture indices included, are read from the material buffer. That way materials with the same graph shape share one generated shader, one Slang module and one pipeline.

**Draws are binned by pipeline inside each batch.** GPU culling compacts each bin separately.

**The G-buffer is repacked** to stay within 8 attachments: position moves to depth reconstruction, which frees a 128-bit unsigned-integer target for the new lobes. A new shared `bsdf.slang` does the lighting.

## Milestones (each can be tested on its own)

### M0 – Toolchain
- **Override the vcpkg MaterialX package** in `vcpkg-overlays/ports/materialx`, copied from vcpkg's own port:
  - Add a `slang-generator` feature that sets `MATERIALX_BUILD_GEN_SLANG=ON` (the upstream option defaults to ON in 1.39.5; make it explicit).
  - Turn the MSL generator off.
  - Install `libraries/` to `share/materialx/libraries`.
- **Override the triplets** (`vcpkg-overlays/triplets/x64-linux.cmake`, `x64-windows.cmake`) to force MaterialX to **dynamic** linkage. Otherwise the static MaterialX inside `libusd_hdMtlx.so` and our own copy each get separate registries.
- **New `vcpkg-configuration.json`** that registers both overrides. `Makefile` and `make.ps1` then work without changes.
- **`vcpkg.json`:** add `"materialx"` to the usd features, plus a dependency on `materialx[slang-generator]`.
- **CMake:**
  - `find_package(MaterialX CONFIG REQUIRED)`.
  - Fail with a clear error if `TARGET hdMtlx` is missing.
  - New library `whzmaterial` (`src/engine/material/`) that links MaterialXCore, Format, GenShader and GenSlang, and **not USD**.
  - `hdWolfi` also links `hdMtlx`.
  - Install the MaterialX runtime libraries the same way Slang's are (`src/hydra/CMakeLists.txt:142`).
- **Resources:**
  - Copy the MaterialX libraries to `resources/mtlx-libraries`.
  - Copy our own definitions from `src/engine/material/mtlx/` to `resources/mtlx-wolfi`.
  - Mirror the existing `hdWolfiShaderResources` rules (`src/hydra/CMakeLists.txt:130-150`).
  - Pass the library paths through the renderer creation info, the same way `shaderDirectory` is passed (`Renderer.h:26`, located near `EngineAdapter.cpp:152`).
  - **Do not** use `HdMtlxStdLibraries()`, because its path is baked in at build time.
- **First check:** confirm that GenSlang builds and that `libraries/targets/genslang.mtlx` inherits from `genglsl`.
- **Test:** new `MaterialXToolchainTest`. It loads the libraries, generates stock GenSlang code for `standard_surface_brass_tiled.mtlx`, and compiles it to SPIR-V through Slang. It must pass on Linux and on Windows.

### M1 – Engine infrastructure (no visual change)
- **Compiling from source strings** (`src/core/ShaderModule.cpp`, `Context.cpp:720`):
  - A second `ShaderModule` constructor that calls `ISession::loadModuleFromSourceString`, with a unique module name `mtl_<hash>` and a virtual path inside the shader directory so `#include` resolves.
  - Move the shared compose, link and SPIR-V code into one helper.
  - Add `Context::createShaderCompiler(dir)`, which owns its own `IGlobalSession` so compiles can run off the render thread without `_slangMutex`.
- **Pipelines** (`src/core/Pipeline.h/.cpp`):
  - `GraphicsPipelineDescriptor::layoutFrom` reuses the deferred pipeline's layout and set layouts, so the existing descriptor sets stay compatible.
  - A `VkPipelineCache` owned by the Context, saved to disk and keyed by driver UUID.
- **Samplers:** set 2 becomes a fixed table of 32 samplers (address mode for u × v × filter). Raise the device-limit check to match.
- **Textures** (`Renderer.cpp:942-1097`):
  - Generate mips at upload; the support already exists in Context.
  - The texture-cache key becomes `file|format`, since samplers are no longer per texture.
  - Prefetch iterates over the material instance's textures.
- **Material records:**
  - A 64-byte `MaterialHeader` replaces `Material`/`MaterialData`. It holds fallback baseColor and opacity, emission and metallic, roughness, flags, the shader key, and `paramOffset`.
  - A variable-length parameter block follows the header, 16-byte aligned. `materialIndex` becomes `recordOffset/16`.
- **Binning:**
  - `IndirectDrawAndMeshData` gains `uint bin` and becomes 32 bytes. Update `MeshData.h`, `common.slang` and `culling.slang`.
  - Within each batch, commands are sorted by bin, and `meshIndex` keeps its original value.
  - Culling uses `isVisible(draw.meshId)` and an atomic counter per bin: `count[bin]` / `binFirst[bin]`.
  - Drawing (the draw lambda around `Renderer.cpp:2027`): for each bin, bind its pipeline (or the fallback) and call `vkCmdDrawIndexedIndirectCount` over that bin's range.
- **`SurfaceBatch.h`:**
  - `BatchSource` holds a span of textures and a `const MaterialInstance*`, replacing `views[4]` and the metal/rough fields.
  - The record writer patches batch-local texture indices.
- **Tests:**
  - `SurfaceBatchTest` covers bins, record offsets and texture remapping.
  - New `EngineCullingTest` checks per-bin counts.
  - Existing golden images are unchanged.
  - `SlangShaderInterfaceTest` is updated.

### M2 – G-buffer repack and new BSDF (still fed by the old parameters)
- **Formats change** in `DeferredShading.cpp:8-15`. All packing lives in a new `gbuffer_pack.slang`.

  | RT | Format | Contents |
  |---|---|---|
  | 0 | RGBA16F | base rgb, specular weight |
  | 1 | RGBA16F | shading normal (octahedral), geometric normal (octahedral) |
  | 2 | RGBA16F | emission rgb, coat roughness |
  | 3 | RGBA16F | metallic, roughness, dielectric F0 from IOR, coat weight |
  | 4 | R32G32B32A32_UINT (replaces position) | specular color + model flags; sheen color + sheen roughness; coat normal (octahedral); transmission, coat F0, opacity |
  | 5–7 | unchanged | velocity and the two ID targets |

- **World position is reconstructed from depth** (helper in `frame.slang`). Update `lighting.slang` (`shadeDirect`, `shade`, `resolveHorizon`) and `ssao.slang`.
- **New `bsdf.slang`,** shared by direct and ambient lighting:
  - Dielectric and metal F0 with specular tint.
  - Multiple-scattering energy compensation (Fdez-Agüera).
  - A GGX coat lobe that attenuates the layers below.
  - Sheen: Charlie distribution with Neubelt visibility, plus a fitted albedo for image-based lighting.
  - Thin-walled transmission approximated by a lookup along the refracted direction in the environment probe.
  - Opacity as a dithered discard, resolved by TAA.
- **Lookup table:** replace the analytic `environmentBrdf` (`lighting.slang:318`) with a 128² table (A, B, sheen E) computed by a compute shader at init.
- **Tests:**
  - Reconstructed position matches the stored position (before the position target is removed).
  - White furnace sweep: energy stays at 1 ± ε.
  - `EngineShaderReferenceTest` gets CPU references for coat and sheen.
  - Re-baseline the golden images.

### M3 – Code-generation library (`src/engine/material/`)
- **`mtlx/wolfi_defs.mtlx`** declares `targetdef genwolfi inherit="genslang"`, plus Slang source implementations of these surface nodes, each filling `WolfiSurface`:
  - `ND_standard_surface_surfaceshader`
  - `ND_open_pbr_surface_surfaceshader`
  - `ND_gltf_pbr_surfaceshader`
  - `ND_UsdPreviewSurface_surfaceshader`
  - `ND_surface_unlit`
  - `ND_mix_surfaceshader`
- **`WolfiSlangShaderGenerator : mx::SlangShaderGenerator`:**
  - Target `genwolfi`; no lighting.
  - Pixel stage only, emitted in this order: prelude include, functions, `static` uniform globals, `wolfiLoadParams(uint base)` (explicit `asfloat(buf.Load*)` reads at offsets computed on the CPU), and `WolfiSurface wolfiEvaluate()`.
  - Options: complete shader interface (every input is a buffer value), specular environment and transmission rendering methods set to NONE, and color management in the shader (textures upload as linear UNORM).
- **`material_prelude.slang`:**
  - `WolfiVertexData vd` (texcoord_0/1, world normal, tangent and bitangent, position, color_0).
  - `WolfiTexture { int image; int sampler; }` with the sampling functions the genslang image implementations call. Read their exact signatures first.
- **Normalization before generation:**
  - Prune to the elements reachable from the terminal.
  - Rename nodes in topological order.
  - Bind primvars to fixed slots (primvars we can't provide become constants, with a warning).
  - Drop unconnected inputs that are still at their defaults.
  - `ShaderKey = hash(source + prelude version + generator version)`.
- **Outputs:** `MaterialLayout` (fields, offsets, texture flags, size) and `MaterialInstance` (value bytes, texture bindings, required primvars).
- **Threads:** one `GenContext` per thread; the library document is shared read-only.
- **G-buffer shader assembly:**
  - The generated module is the prelude, the generated code, then `#include "gbuffer_material.slang"` (today's `shadeGBuffer`, picking and masked-shadow entries, now calling `wolfiLoadParams` and `wolfiEvaluate`).
  - The vertex stage stays in `gbuffer.slang`.
  - Fallback: `material_default.slang`, which evaluates only the header.
- **Tests:**
  - Generate and compile the MaterialX example set: standard_surface (brass_tiled, marble_solid, wood_tiled), open_pbr (aluminum_brushed, car_paint, velvet), gltf_pbr, UsdPreviewSurface, unlit and mix.
  - Key stability: renamed or re-valued copies give the same key; different graph shapes give different keys.
  - Layout round-trip: a compute shader reads the parameters back and the bytes are compared.

### M4 – Runtime integration
- **`MaterialShaderCache`:** key → {Pending/Ready/Failed, pipeline, refcount}.
  - Compiles asynchronously on `bshoshany-thread-pool`, 1–2 threads.
  - The render thread collects finished compiles at frame start, increments `shaderGeneration` and re-sorts the commands into bins.
  - The fallback pipeline draws until a material's pipeline is ready.
  - Above 256 keys, new keys use the fallback, and a stat records it.
- **Mesh grouping** (`Renderer.cpp:1704-1750`): UV names come from `MaterialInstance::primvars`.
- **glTF** (`GLTFLoader.cpp:206`): build `gltf_pbr` documents, using `gltf_colorimage`, `gltf_image` and `gltf_normalmap`, plus the KHR extension values. Fill the header with the plain factors.
- **Tests:** `EngineRendererTest` with three graph shapes. The first frame is all fallback; the frame after the compiles finish matches the golden image. Report pipeline-count and compile-time stats.

### M5 – Hydra
- **Advertise `mtlx`** in `Plugin.cpp:25-32` and `Renderer.cpp:667-681` (render contexts and shader source types).
- **`HdWolfiMaterial::_Sync`:**
  - Read the network with `GetMaterialNetwork({mtlx})`, which falls back to universal, and wrap it in `HdDataSourceMaterialNetworkInterface`.
  - Rename UsdPreviewSurface node types to their `ND_*` names: `ND_UsdPreviewSurface_surfaceshader`, `ND_UsdUVTexture_23`, `ND_UsdPrimvarReader_*`, `ND_UsdTransform2d`. Check the exact names against the stdlib.
  - Build the document with `HdMtlxCreateMtlxDocumentFromHdMaterialNetworkInterface(..., wolfiLibs, &texPrimvarData)`.
  - Patch `filename` inputs to their resolved paths and collect the required primvars.
- **`Session.h:37`:** `HdWolfiMaterialData` holds `shared_ptr<const whzmaterial::MaterialSource>` plus the header constants. `HdWolfiTextureData` and the six slots are removed.
- **`EngineAdapter.cpp:342`** forwards the source.
- **Remove the old code** (the six-slot extraction, `ReferenceMaterial` at `Renderer.cpp:85`, `TextureBinding`) once the golden images match.
- **Update `src/hydra/README.md:251`.**
- **Tests:**
  - `UsdviewSurfaceTest` and `UsdviewBistroMaterialTest` show no regression.
  - New `tests/hydra/resources/mtlx/` with networks authored inline and `.mtlx` file references, plus golden images. Tests set `PXR_MTLX_STDLIB_SEARCH_PATHS`.

### M6 – Extras
Opacity cutout in shadow pipelines, coat normal, tuned transmission, UDIM, an on-disk SPIR-V cache, and hot reload.

## Critical files
- **Build:** `vcpkg.json`, `CMakeLists.txt`, `src/hydra/CMakeLists.txt`; new `vcpkg-configuration.json` and `vcpkg-overlays/`.
- **Core:** `src/core/ShaderModule.cpp`, `src/core/Context.cpp/.h`, `src/core/Pipeline.h/.cpp`.
- **Engine:** `src/engine/Renderer.cpp`, `SurfaceBatch.h`, `MeshData.h`, `RenderScene.h`, `DeferredShading.cpp`, `GLTFLoader.cpp`; new `src/engine/material/`.
- **Shaders:** `common.slang`, `gbuffer.slang`, `lighting.slang`, `culling.slang`, `ssao.slang`; new `bsdf.slang`, `gbuffer_pack.slang`, `material_prelude.slang`, `gbuffer_material.slang`, `material_default.slang`.
- **Hydra:** `src/hydra/SurfacePrims.cpp`, `Session.h/.cpp`, `EngineAdapter.cpp`, `Plugin.cpp`, `Renderer.cpp`.
- **Tests:** `tests/hydra/CMakeLists.txt`; new resources under `tests/hydra/resources/mtlx/`.

## Risks
1. **GenSlang maturity in 1.39.5:** some genglsl node implementations may not translate. Mitigation: the example sweep in M0 and M3, plus per-node overrides under `genwolfi`.
2. **ABI and duplicate registries** between hdMtlx and our code: use shared MaterialX, with one version pinned.
3. **Normalization gaps** cause one compile per material: the key-stability test and compile stats catch this.
4. **Compile hitches:** covered by the fallback shader, async compilation and the pipeline cache.
5. **Depth-reconstruction precision** on large scenes: validate SSAO on Bistro.
6. **Descriptor limits:** 32 samplers, and more textures per batch means more batch flushes.
7. **`.mtlx` references in an installed usdview** depend on the stdlib search-path environment variable; document this.
8. **Windows:** ship the MaterialX DLLs, and run the M0 test in Windows CI.

## Verification
- Build: `make` on Linux, then `ctest --test-dir build` (all existing tests plus the new ones from each milestone).
- Windows: `make.ps1`, then ctest.
- Visual check: `usdview` with `HdWolfi` on `tests/hydra/resources/mtlx/*.usda` and `surface.usda`. Compare against Storm (MaterialX in GLSL) for a rough match, and against the golden images.
- Set `HD_WOLFI_DUMP_SHADERS=1` to inspect the generated Slang for each shader key.
