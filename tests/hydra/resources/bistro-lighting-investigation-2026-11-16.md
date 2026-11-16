# Bistro lighting investigation — 2026-11-16

The current Slang migration is not visually equivalent to the previous Hydra GLSL
renderer. The earlier build/test acceptance did not establish Bistro lighting
correctness and is superseded by this finding for visual acceptance.

## Reproduction

Run `UsdviewBistroLightingDiagnostic.py` through the matching OpenUSD 26.08
`testusdview`, selecting the optimized build-tree WOLFI plugin, against
`build-hydra-2608/bistro-conversion/Bistro_USD/Bistro.usdc`.
The diagnostic uses the same camera for four captures, disables usdview's generated
camera light, and changes only lighting. The renderer still supplies its own camera
spotlight when no eligible positional scene light exists.

The USD stage declares **metersPerUnit = 1.0**, has no authored lights, and its
world bounds are approximately (-62.46,-96.48,-7.56) to (111.30,87.94,43.53).

Within the central geometry region, pixels with any RGB channel >= 30 are counted
as non-dark; pixels with every RGB channel >= 250 are counted as clipped white.
These thresholds describe the observed clipping, not a general image-quality test.

| Case | Non-dark pixels | Clipped-white pixels | White fraction |
| --- | ---: | ---: | ---: |
| Engine camera fallback | 32,106 | 28,138 | 87.64% |
| Added dome, intensity 0.8 | 32,106 | 28,138 | 87.64% |
| Explicit camera-position point, intensity 5 | 32,106 | 28,138 | 87.64% |
| Same point, intensity 0.000005 | 1,151 | 0 | 0% |

The fallback, dome and intensity-5 captures have identical measured RGB means
and counts. Reducing direct-light intensity removes clipping but produces a dark,
blue-ambient scene; it does not restore the dome-lit appearance.

Raw data: [JSON measurements](bistro-lighting-investigation-2026-11-16.json).
Captures are `/tmp/wolfi-bistro-light-{camera-fallback,dome,explicit-intensity-5,explicit-intensity-5e-6}.png`.

## Causes confirmed in source

1. **The lighting model changed during migration.** The pre-migration index's
   `src/engine/shaders/lighting.frag` handles up to eight lights, adds dome lighting
   as `base.rgb * light.color`, distinguishes directional/positional/spot lights,
   and uses a bounded camera-facing fallback when no lights exist. The migrated
   `Renderer.cpp` selects only Point/Spot lights, excludes domes/directional lights,
   and otherwise supplies a camera spotlight with RGB (5,5,5). Therefore the
   benchmark's intensity-0.8 dome no longer lights anything.
2. **Distance scaling is incompatible with the previous Hydra input convention.**
   The new shader computes distance as `length(lightPosition-worldPosition)*0.001`
   before inverse-square attenuation, copied from the example's millimeter-scale
   setup. Hydra supplies unconverted USD scene coordinates; this Bistro stage is
   in meters. At raw distance 200, current attenuation is approximately 24.94,
   while the old Hydra shader's `1/distanceSquared` is 0.000025. Combined with the
   bright fallback and UNorm output, this causes extensive clipping. The small
   denominator floor makes the ratio distance-dependent at short distances.
3. **Previous tests missed scene appearance.** `UsdviewBistroMaterialTest.py`
   checks ingestion counts and saves an image; it does not assert lighting quality
   or dome response. The performance fixture also creates a now-ignored dome.
   Numerical tests verify the chosen example equations with controlled inputs;
   passing those equations does not establish the old Hydra appearance. Some
   presentation assertions explicitly allowed saturated output.

The source comparisons and controlled captures establish a host lighting-policy
and input-scale regression. There is no evidence from this investigation that a
descriptor or matrix-layout failure is required to explain the clipping: an
explicit light at the same camera transform reproduces the fallback result.

## Correction needed

Recovering the previous Hydra Bistro appearance requires restoring its dome,
headlight and light-type behavior in Slang, with an explicit scene-unit convention
for attenuation. That differs from the migration plan's chosen single-example-
spotlight contract, so the intended compatibility target must be settled before
changing the lighting model. A Bistro regression should check both clipping and
the response to dome/intensity edits, in addition to ingestion and numerical tests.

This investigation changes no renderer behavior and performs no staging, commits
or system installation.

## Subsequent correction — 2026-11-16

The follow-up now implements explicit distance units and a camera-fallback switch.
Hydra uses `wolfi:metersPerUnit=1.0` by default; native millimeter callers retain
their .001 default. `wolfi:enableCameraLight=false` removes direct and ambient
fallback illumination while preserving selected scene lights and material emission.
The renderer's automatic fallback is separate from usdview's scene-light switches.
The unit setting is explicit; it is not automatically read from stage metadata.

SSAO also had separate integration bugs: it projected world positions as view
positions, multiplied a column-major projection in the wrong order, omitted the
negative-viewport Y mapping, used the wrong RH depth comparison and generated
the hemisphere in the wrong basis. Background tests used arbitrary world Z and
distance-to-origin cutoffs. Those are corrected using frame view transforms,
the G-buffer validity channel and a local +Z hemisphere. Noise is no longer
reseeded each frame. The original flat-plane assertion accepted completely black
AO; it now requires neutral AO, and a raised-plane test requires real contact
occlusion plus invariance under common scene/camera translation and rotation.

Controlled Bistro captures after these corrections have **zero clipped-white
pixels** in the same ROI. Enabling SSAO changes 13,066 pixels; repeating the same
static view changes **zero** pixels. Turning off the camera fallback removes its
illumination; the small remaining ROI pixels include emission and viewport overlays.
See [correction measurements](bistro-lighting-fix-2026-11-16.json) and
`../UsdviewBistroLightingTest.py` for the executable regression.

This does not restore dome/directional or multiple-light contributions. The scene
therefore becomes dark when it has no authored illumination and the fallback is
disabled; matching the old dome-lit appearance remains a separate compatibility
change. Sixteen-sample SSAO retains spatial sampling noise without a denoiser.
