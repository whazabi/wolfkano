# Shared Slang renderer

`Renderer` is the shared native deferred renderer used by Hydra and the standalone
deferred example. Hosts provide a Vulkan context, explicit shader bundle directory,
upload submission callback, scene snapshot, frame inputs, and four output images
(color, depth, primitive ID, instance ID). The context creates and owns the Vulkan
device, and the caller shares the context with the renderer. Keep each returned
completion token alive until submission completes, and wait for a frame slot's
completion before reusing it.

All engine shader modules and includes live in `shaders/*.slang`. Runtime lookup
uses the supplied directory, independent of the executable and working directory.
Compilation uses SPIR-V 1.3, row-major defaults, explicit matrix qualifiers and
named entry points. A compiler error reports its module, entry point and diagnostics.
There is no engine GLSL fallback. Installed bundles include the Slang compiler
and SPIR-V optimizer library.

The bindless path uses `common.slang`, `gbuffer.slang` and `shadowPass.slang`.
The renderer packs world-space vertices and builds texture, material and draw
tables. Each batch records one multi-draw indirect command per pass. The
`fragmentWithPicking` entry point in `gbuffer.slang` adds primitive and instance
IDs to the standard G-buffer outputs. The example uses one linear repeat sampler
for all its material maps.

The renderer requires Vulkan 1.3, dynamic rendering, and bindless draws. Contexts
enable `dynamicRendering`, `multiDrawIndirect`,
`drawIndirectFirstInstance`, `shaderDrawParameters`,
`shaderSampledImageArrayDynamicIndexing`, `runtimeDescriptorArray`, and
`shaderSampledImageArrayNonUniformIndexing` at device creation. Context creation
throws if no physical device supports these features.

The algorithms follow the original `examples/mesh/resources/shaders` sources:
six G-buffer outputs, tangent-space normal reconstruction, metallic/roughness
blue/green channels, emissive textures, velocity, spotlight BRDF/cone/distance
calculations, 16-tap PCF, and 16-sample SSAO. Primitive/instance IDs occupy color
attachments seven/eight. Devices must support eight fragment color outputs and
eight fragment samplers. Selection is drawn as a separate Slang overlay.

Supply `FrameRequest.view`, `projection`, `camera`, and a stable `cameraId`.
Previous-view history follows recorded frames rather than frame-slot reuse;
changing camera identity resets it. `hasPreviousView`/`previousView` can override
history for offline evaluation. Build camera projections with `Depth.h`.
Perspective and orthographic projections place the near plane at 1 and the far
plane at 0. Native outputs, camera attachments, and shadow maps use reversed
32-bit float depth. The Hydra adapter requests forward depth only for its
OpenUSD depth AOV and host compositing.

The first visible positional light in scene-ID order is selected automatically.
`primaryLightId` chooses an explicit scene light. Invalid explicit selections
produce a diagnostic and use the camera spotlight. Directional and dome lights
do not contribute. Camera fallback RGB is (5,5,5); ambient is (0.03,0.12,0.24).
Every positional light uses the reference spotlight model, including its original
cone values and host-supplied distance scaling. SSAO and shadows are enabled by
default and can be controlled through `FrameRequest` or Hydra settings.

`FrameRequest.lightDistanceScale` explicitly converts scene distances to meters;
the native default is .001 for the original example. Hydra supplies 1 by default,
matching the meter-authored Bistro USD. `enableCameraLight=false` disables both
direct and ambient camera-fallback contributions without disabling selected scene
lights or emissive materials. The shadow filter compares each texel against
the receiver triangle's plane in reversed light-space depth.

SSAO adapts the world-space G-buffer into RH view space through frame binding 4.
It projects column vectors, flips UV Y for the negative viewport, compares depth
with the RH sign and samples a hemisphere around the geometric normal. Samples
from the source texel or on the receiver plane do not contribute occlusion.
A stable noise seed avoids temporal
noise reseeding without requiring history images or additional push-constant capacity.

Materials intentionally follow the example contract. Untextured base color is
gray (0.5). Constant diffuse/emissive colors, texture scale/bias and opacity/cutout
inputs do not affect shading; geometry and shadows remain opaque. Combined
metallic/roughness textures must share source, UV, wrapping and color space, with
green roughness and blue metallic channels. Otherwise scalar factors are used,
without decoding the incompatible textures or baking. Authored tangents are kept;
missing tangents are generated from geometry/UVs.

The six internal G-buffer images total 56 bytes/pixel per frame slot, excluding
allocation alignment, IDs, depth, AO, shadows and host color. `gbufferBytes` reports
their Vulkan allocation requirements across retained slots. Texture loading stays
bounded and incremental; camera, light and parameter edits retain geometry.

`WhazabiEngineRendererTest` exercises rendering, material defaults, primary-light
selection/fallback, selection, picking, effects and frame lifetimes.
`WhazabiEngineShaderReferenceTest` checks numerical G-buffer/lighting/PCF/SSAO
fixtures. The deferred renderer and the mesh example use `culling.slang` to
pack visible indirect commands and their metadata. Each batch's GPU counter
supplies the draw count to `vkCmdDrawIndexedIndirectCount`.
`WhazabiEngineCullingTest` checks compacted output across five workgroups.
`WhazabiEngineDepthPyramidTest` covers odd/1D/multilevel and regenerated pyramids.
Each native test accepts `--validate`. `WhazabiSlangShaderInterfaceTest` compiles
all engine entry points and checks reflection against the native ABI.
