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
`gbuffer.slang` holds the vertex stage; the fragment stage is
`gbuffer_material.slang`, which evaluates a material module through
`wolfiLoadParams`, `wolfiSetVertexData` and `wolfiEvaluate`. The default
material (`material_default.slang`) reads the header and four textures;
generated MaterialX materials replace it (`material/` below).
The renderer packs object-space vertices and builds texture, material and draw
tables. Each batch records one multi-draw indirect command per pass.

Batch geometry is indexed. `BuildGeometry` merges triangle corners that share a
point and have bit-identical normal, UV and authored tangent into one vertex.
Generated tangents are averaged over the merged corners and stay separate where
their handedness differs, so UV mirror seams keep distinct vertices. Each vertex
is a float3 position (12 bytes) plus `SurfaceAttributes` (16 bytes): an
octahedral snorm16 normal, an octahedral 15-bit tangent with its handedness bit,
and a float2 UV (`SurfaceVertex.h`, decoded in `common.slang`). A batch's vertex
buffer holds the position stream, then the attribute stream at an offset aligned
for storage descriptors. Opaque shadow passes read positions only (masked
materials below). Draws take their
material from the draw record (`SurfaceDrawCommand`, 32 bytes): its
`materialIndex` is the byte offset / 16 of a material record, a 64-byte
`MaterialHeader` (base color, opacity, emission, metallic, roughness) followed
by the material shader's parameter block (`MeshData.h`, `common.slang`). The
default shader's block holds four batch-local texture indices and their
sampler-table indices. A batch's draws are sorted into bins, one per material
shader; each bin is its own indirect draw, and a push constant gives the
vertex shader the bin's first command slot. GPU culling compacts every bin into
its own range with its own count. Textures upload with a full mip chain, and set
2 is a fixed table of 32 samplers (address mode u × v × linear/nearest,
`SamplerTable.h`; the index encoding is in `SamplerIndex.h`). The index buffer stores batch-absolute vertex
indices, so every draw has a zero vertex offset. A geometry splits into parts
when it would exceed a batch's vertex or index limit, and a part is never split
across batches. The `batchVertices` and `batchIndices` stats report the totals.
A
`DrawTransform` record (model matrix, normal matrix and handedness, set 3
binding 2, indexed by the draw's mesh ID) places each draw in the world, so
transform edits rewrite 144 bytes per draw instead of re-uploading batches.
Transforms and culling bounds are uploaded per frame slot only after a `Sync`
changed them; static frames upload neither. The
`fragmentWithPicking` entry point in `gbuffer.slang` adds primitive and instance
IDs to the standard G-buffer outputs. The example uses one linear repeat sampler
for all its material maps.

The renderer requires Vulkan 1.3, dynamic rendering, and bindless draws. Contexts
enable `dynamicRendering`, `multiDrawIndirect`,
`drawIndirectFirstInstance`, `shaderDrawParameters`,
`shaderSampledImageArrayDynamicIndexing`, `runtimeDescriptorArray`, and
`shaderSampledImageArrayNonUniformIndexing` at device creation. Context creation
throws if no physical device supports these features.

The G-buffer is packed by `gbuffer_pack.slang`: base color and specular
weight; octahedral shading and geometric normals; emission and coat roughness;
metallic, roughness, dielectric F0 and coat weight; an RGBA32_UINT target with
specular color, model flags, sheen, coat normal, transmission, opacity and coat
F0; velocity. No target stores positions: lighting and SSAO reconstruct them
from the camera depth (`frame.slang`, which removes the TAA jitter). Shadow
lookups move the reconstructed position off its surface, toward the light, by
the depth's rounding (`worldPositionError`); otherwise surfaces shadow
themselves wherever it lands just behind the shadow map's depth. Materials
fill a `GBufferSurface`; partial opacity is a screen-space dither that TAA
resolves.

Direct and image-based lighting share one surface model, `bsdf.slang`: a GGX
coat over Charlie sheen over a metal/dielectric base (GGX specular with
height-correlated Smith visibility and specular color, Lambert diffuse,
transmission). Transmissive materials (`MaterialInstance::transmissive`,
header flag `kMaterialFlagTransmissive`) get bins of their own, which the
G-buffer pass skips. After the opaque composite, the frame copies the lit scene
(with mips) and its depth, draws the transmissive bins into the G-buffer over
the opaque surfaces, draws their farthest depth (positions only, for the
thickness), and shades them with `lighting.slang`'s `fragmentTransmission`.
Thin-walled surfaces show the scene straight behind them. Solid ones refract
the view ray in and out (Filament's solid-sphere approximation, IOR from the
specular F0). Roughness blurs through the copy's mips, and the dome probe covers
rays that leave the screen. Lights behind a transmissive surface pass through a GGX
lobe of the base roughness around the view ray's continuation (the light
mirrored to the front, as glTF's thin-walled transmission). One transmissive
layer refracts only the opaque scene: glass behind glass is not seen through
glass. Layers pass on what
the layer above leaves of its directional albedo, and specular lobes carry
Fdez-Agüera's multiple-scattering energy compensation, so white materials
reflect all the energy of a uniform environment. The directional albedos come
from a 128² table (`BrdfLut`, `brdf_lut.slang`: split-sum A and B, sheen
albedo) that the first recorded frame computes; lighting samples it at
binding 14.

MaterialX materials compile through `material/` (`whazabi_material`, no
Vulkan). `WolfiShaderGenerator` is MaterialX's Slang generator retargeted as
`genwolfi`: it emits only the pattern graph, ending in Wolfi's surface-node
functions (`material_surfaces.slang`), which fill a `GBufferSurface`. Every
input value, texture indices included, is read from the material record by
the generated `wolfiLoadParams`, so materials with the same graph shape share
one source, one key (`ShaderKey`) and one pipeline. `MaterialGenerator`
normalizes a material (flattened, nodes renamed in a fixed walk), generates
it and returns a `MaterialInstance`: the shared shader with its parameter
layout, the parameter bytes, texture bindings with sampler-table indices and
color spaces (the shader decodes color spaces, so textures upload
unconverted), and the primvars it reads. `GBufferModuleSource` makes the
complete fragment module; generated modules include `material_prelude.slang`.

The renderer draws scene materials that carry a MaterialX document
(`SurfaceMaterial::mtlx`) with generated shaders. Set
`RendererCreateInfo::materialLibrary` to a library root. Sync generates each
material once per document; `MaterialShaderCache` compiles each shader key
on worker threads and the next Record publishes it. Each bin of draws binds
its shader's pipeline once ready; until then, or if generation or compilation
fails, the default shader draws the material's `SurfaceMaterial` constants
(the record header). `WaitForMaterialShaders` blocks until queued compiles
finish. The glTF loader converts its materials to `gltf_pbr` documents.

Set `RendererCreateInfo::shaderCacheDirectory` to keep compiled material
SPIR-V across runs. A file is named by the shader key and
`ShaderSourceFingerprint`, a hash of the Slang build tag and every `.slang`
file in the shader directory, so an edited engine shader or a new Slang never
reuses stale code. Files are validated (header, key, fingerprint, size) and
written atomically; unreadable ones are recompiled and rewritten. Stats:
`materialSpirvCacheHits`, `materialSpirvCacheWrites`. `pipelineCachePath`
keeps the Vulkan pipeline cache.

UDIM textures: a file name containing `<UDIM>` loads the tiles 1001 to 1100
that exist on disk. The record gets a table of their image indices after the
parameter block (-1 for missing tiles), and the texture field points at it
(`wolfiLoadTexture` in `material_prelude.slang`). Sampling picks the tile under
the texture coordinate, clamps within it and samples with the continuous
coordinates' gradients; coordinates outside the 10 × 10 tiles and missing
tiles read as zero. Stat: `materialUdimTextures`.

Hot reload: `Renderer::ReloadMaterialShaders()`, or
`RendererCreateInfo::watchShaderSources` (Sync checks the shader directory's
`.slang` names, times and sizes at most twice a second), recompiles every
held material shader when `ShaderSourceFingerprint` changed. Materials keep
drawing with their current pipelines until the replacements are ready; a
replacement that fails to compile keeps them and prints the diagnostics
(`materialShaderReloads`, `materialShaderReloadFailures`). Only material
modules reload; the fixed passes (lighting, SSAO, the default material) keep
the shaders they were created with.

Shadow maps honor opacity. A generated material is masked
(`MaterialInstance::masked`, header flag `kMaterialFlagShadowMasked`) when an
opacity input of its surface (`opacity`, `geometry_opacity`, glTF's
`alpha_mode`, also through `mix`) is connected or not at its opaque default.
Each shader compiles a second entry point, `fragmentShadow`
(`gbuffer_material.slang`), paired with `shadowPass.slang`'s `vertexMasked`.
Shadow passes draw a batch in one opaque draw unless a bin holds a masked
record and its shadow pipeline is ready; then each bin draws separately, the
masked ones with their shader's shadow pipeline, which evaluates opacity
for flagged records and discards with the G-buffer's dither (PCF filters it).
Other records in such a bin stay opaque. The default shader's shadows stay
opaque.

Other algorithms follow the original example shaders (since removed):
tangent-space normal reconstruction, metallic/roughness
blue/green channels, emissive textures, velocity, spotlight cone/distance
calculations and 16-tap PCF. SSAO is a horizon scan (below).
Primitive/instance IDs occupy color attachments seven/eight. Devices must support
eight fragment color outputs and 32 samplers per stage and set. Selection is a
screen-space outline: a full-screen pass compares the ID outputs with the
selected prims and marks their visible pixels in an `S8_UINT` stencil image, and
a second pass, stencil-tested to the unmarked pixels, colors those within two
pixels of a mark (`selection.slang`). Devices must support sampled `S8_UINT`
stencil attachments.

Supply `FrameRequest.view`, `projection`, `camera`, and a stable `cameraId`.
Previous-view history follows recorded frames rather than frame-slot reuse;
changing camera identity resets it. `hasPreviousView`/`previousView` can override
history for offline evaluation. Build camera projections with `Depth.h`.
Perspective and orthographic projections place the near plane at 1 and the far
plane at 0. Native outputs, camera attachments, and shadow maps use reversed
32-bit float depth. The Hydra adapter requests forward depth only for its
OpenUSD depth AOV and host compositing.

The engine renders up to `maxLights` (16) visible lights in scene-ID order.
`primaryLightId` gives a visible light the first slot. If the scene has no
visible lights, the optional camera spotlight provides RGB (5,5,5) and ambient
RGB (0.03,0.12,0.24). The first selected non-dome light supplies the ambient
fill. Emissive surfaces also contribute without scene lights.

Point lights use six shadow faces, directional lights use an orthographic
shadow map, and spotlights use a perspective map or six faces for wide cones.
Dome lights read `RenderLight::texture`, a latlong image
with +Y at the top row and the image center facing +Z in the dome's local
space; the dome transform rotates it. Without a file the dome is uniformly
white. Like EEVEE's world lighting, `EnvironmentPass` splits the image when
`Sync` decodes it:

- Sun extraction: texels brighter than eight times the image's mean luminance
  are grouped into up to five spots, each the connected bright texels within
  0.25 radians of its peak. The radiance above the threshold becomes an
  infinitely distant directional sun with its own shadow map; its color is
  that excess integrated over the spot's solid angle, its direction the
  excess-weighted mean. The texels keep the threshold, so energy is conserved.
- World probe: the remaining residual image becomes band-two spherical
  harmonics of its irradiance (computed on the CPU, passed in the frame data)
  for diffuse light, and a 128-pixel cube prefiltered for six GGX roughness
  levels for specular light, weighted by the BSDF's lookup table.
- Background: like Storm's skydome, the full image becomes a half-float cube
  whose faces are a quarter of the image width (at most 2048) with a full mip
  chain. It is sampled trilinearly with the hardware-selected mip, so detail
  smaller than a pixel filters to its mean instead of aliasing.

Only the first selected dome is used; other domes are skipped. Dome color,
intensity and exposure scale the image. Eight-bit images are treated as
sRGB and floating-point images as linear. `FrameRequest.showDomeBackground`
(default on) draws the dome image behind geometry instead of `clearColor`.
Lighting, selection and curves render into an internal linear half-float scene
color. A final display pass (`shaders/display.slang`) is the only pass that
writes the host's color output; `FrameRequest.encodeSRGB` (default off) makes
it sRGB-encode the image for hosts that display it without their own color
correction.

Temporal anti-aliasing (`FrameRequest.enableTAA`, default off) resolves the
scene color before the display pass (`TAAPass`, `shaders/taa.slang`). The
G-buffer projection is offset by an eight-frame Halton(2,3) sub-pixel jitter;
lighting uses the unjittered matrices. The resolve reprojects the previous
result along the G-buffer velocity of the nearest pixel in each 3x3
neighborhood, or along the camera motion where there is no geometry, samples
it with a Catmull-Rom filter, clips it to the YCoCg variance box of the
current neighborhood and blends 10% of the new frame (more with fast motion)
with luminance weights. A still frame, where the camera, request, scene
versions and texture loads all match the previous TAA frame, instead adds one
sample of a 64-point jitter sequence to a plain running average of the
unfiltered history, so edges settle on their coverage rather than flickering
between jittered samples. After 64 still samples the image is final: the
resolve is skipped, the history is displayed as is, the G-buffer stops
jittering, and `taaConverged` reports 1. History is two half-float images shared by all frame
slots, so hosts must submit frames in order; it resets on a resize, a
`cameraId` change or a frame without TAA. Known limits: velocity has camera
motion only (moving objects rely on clipping), curves and the selection
outline take the velocity beneath them, and the depth and ID outputs carry
the jitter.
Each shadow comparison uses reversed depth and receiver-plane PCF.
`FrameRequest.shadowFilter` selects the filter: `ShadowFilter::PCF` (default)
blurs every edge by a fixed 4x4 texel tent; `ShadowFilter::PCSS` uses
percentage-closer soft shadows. PCSS searches the shadow map (binding 13, the
same maps without comparison) for the average blocker distance, then filters
16 rotated bilinear taps over a penumbra that grows with `RenderLight::size`
(radius for local lights, angular diameter for directional lights and dome
suns, which assume the real sun's 0.53 degrees) and the blocker-receiver
distance. Each blocker's distance is measured to the receiver plane beneath
it; when no blocker found lies within its own penumbra reach, the one nearest
the receiver sets the penumbra. Search and penumbra radii are capped at 0.1
shadow UV. Lights with zero size keep PCF. Interleaved gradient noise rotates
the taps per pixel and, with TAA, shifts every frame (`FrameData::noise`), so
TAA averages the rotations; a still image converges over its 64 samples.
Shadow-map resolution scales with the number of faces to limit GPU memory.
SSAO and shadows are enabled by default and can be controlled through
`FrameRequest` or Hydra settings.

Lighting runs in three passes after the G-buffer, without ray tracing:

1. Direct lighting writes the radiance of scene lights, dome suns and emission
   into a half-float target.
2. SSAO (`SSAOPass`, `shaders/ssao.slang`, `enableSSAO`), a horizon scan after EEVEE's horizon
   scan and GTAO, searches four screen-space slices per pixel, rotated in a 4x4
   pattern, for the highest occluder on each side within
   `FrameRequest.ssaoDistance` meters (default 1). It outputs the
   cosine-weighted visibility, a bent normal and one bounce of indirect diffuse
   light: each occluder that raises a horizon and faces the receiver adds its
   direct radiance over the arc it hides. Only geometry clearly above the
   tangent plane occludes. Disabling it leaves full visibility and no bounce.
3. The composite averages each 4x4 horizon neighborhood on the same surface,
   then adds the ambient fill and dome world light, occluded with Jimenez'
   multi-bounce approximation and evaluated along the bent normal, the indirect
   light, and the probe's specular light with Lagarde's specular occlusion.
   Horizon visibility does not darken direct light or emission.

`FrameRequest.lightDistanceScale` converts scene distances to meters. The native
default is .001 for the original example, and Hydra defaults to 1.

SSAO reconstructs world positions from the camera depth and adapts them into RH
view space through frame binding 4. UV Y flips for the negative viewport, and orthographic projections use
a constant view vector. Its noise is stable from frame to frame and resolved
spatially, so it needs no history images.

Without a MaterialX library (or before a material's generated shader is
ready) materials use the default shader, which follows the older example
contract. The constant diffuse color multiplies the base-color texture (glTF
semantics); a mesh without a usable material uses its displayColor with
metallic 0 and roughness 0.5. Constant emissive colors, texture scale/bias and
opacity/cutout inputs do not affect that shader. Combined metallic/roughness
textures must share source, UV, wrapping and color space, with green roughness
and blue metallic channels. Otherwise scalar factors are used, without
decoding the incompatible textures or baking. Generated MaterialX shaders
evaluate the whole graph, including scale, constants and opacity (a
screen-space dither that TAA resolves); shadow maps stay opaque. Authored tangents are kept;
missing tangents are generated from geometry/UVs.

The six internal G-buffer images total 56 bytes/pixel per frame slot, excluding
allocation alignment, IDs, depth, SSAO and direct-radiance targets, shadows and host color. `gbufferBytes` reports
their Vulkan allocation requirements across retained slots. Texture loading stays
bounded and incremental; camera, light and parameter edits retain geometry.
`RenderScene.transformVersion` marks transform-only edits: mesh revisions stay
the same and the renderer only updates group transforms. Buffer uploads use a
pool of reusable 64 MB staging pages. Up to `RendererCreateInfo.deferredCopyBytes`
(128 MB by default) of copies are recorded into the next `Record` command buffer
instead of a blocking submission; larger uploads flush from `Sync` in 64 MB
chunks. Subsets are indexed by mesh path once per sync. When only geometry
changed and every group keeps its material, textures, IDs, parts and triangle
indices (deformation), the renderer patches those groups' vertex streams in place
instead of rebuilding batches; patch copies are preceded by a barrier against
earlier reads of the same buffers.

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
