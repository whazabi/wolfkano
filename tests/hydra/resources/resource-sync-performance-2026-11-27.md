# HdWolfi first-frame resource synchronization

Koenigsegg Ragnarok, 27 November 2026. The final eight-worker build reduced median resource synchronization from 4.44 s to 1.44 s and the first frame from 6.44 s to 3.40 s. Buffer-copy waits took 109 ms, or 7.6% of the final sync interval. The implementation retains synchronous submission under the 10% decision threshold.

## Measurements

Each cell gives the median and the minimum–maximum range of five fresh processes. Peak RSS covers the entire editor process. Buffer waits include command-slot acquisition and completion of geometry-buffer copies.

| Implementation | Workers | Resource sync (ms) | First frame (ms) | Next frame (ms) | Peak RSS (GiB) | Buffer waits (ms) |
|---|---:|---:|---:|---:|---:|---:|
| Original serial loops | 1 | 4444 (4228–4484) | 6442 (6166–6467) | 8.88 (7.46–10.27) | 11.92 (11.91–11.92) | 314.7 (108.7–353.8) |
| Preallocated batch fill | 1 | 3169 (3115–3316) | 5131 (5078–5320) | 7.71 (7.33–7.94) | 11.89 (11.88–11.89) | 108.7 (108.6–109.6) |
| Preallocated batch fill | 4 | 3049 (3021–3065) | 5069 (4952–5087) | 7.23 (7.17–7.63) | 11.89 (11.89–11.90) | 108.8 (108.7–108.9) |
| Preallocated batch fill | 8 | 3030 (3014–3055) | 4990 (4937–5085) | 7.65 (7.24–7.86) | 11.90 (11.89–11.91) | 108.9 (108.7–109.0) |
| Batch fill + geometry misses | 1 | 2996 (2945–3167) | 5016 (4872–5289) | 7.75 (7.39–7.93) | 11.90 (11.90–11.90) | 109.4 (108.8–110.5) |
| Batch fill + geometry misses | 4 | 2184 (2157–2235) | 4156 (4131–4190) | 7.44 (7.31–7.54) | 11.94 (11.93–11.94) | 109.1 (108.8–109.6) |
| Batch fill + geometry misses | 8 | 2103 (2060–2143) | 4149 (4078–4291) | 7.69 (7.35–7.74) | 11.98 (11.95–11.99) | 109.2 (108.4–110.1) |
| Final, worker-initialized buffers | 1 | 2820 (2807–2846) | 4817 (4795–4834) | 7.44 (7.30–7.75) | 11.90 (11.90–11.90) | 108.9 (108.7–109.8) |
| Final, worker-initialized buffers | 4 | 1642 (1618–1670) | 3617 (3573–3649) | 7.61 (7.21–7.78) | 11.96 (11.94–11.97) | 108.9 (108.6–109.7) |
| Final, worker-initialized buffers | 8 | 1439 (1426–1456) | 3403 (3361–3427) | 7.50 (7.11–7.60) | 11.98 (11.95–11.99) | 109.0 (108.8–109.3) |

The intermediate batch implementation sized vectors on the renderer thread. In the final implementation, workers initialize the packed output directly. At eight workers this reduced median batch-fill time from 760 ms to 116 ms. Median uncached geometry preparation fell from 974 ms in the original to 176 ms. Each final run built 628 geometries from 598 meshes, produced one bindless batch, and flushed 2,606,684,692 bytes in three buffer submissions.

## Procedure

Used the original editor stage-open probe on the NVIDIA GeForce RTX 4090 Laptop GPU. The probe verifies the Release OpenUSD 26.08 libraries and the loaded plugin in `build/plugin/usd/Release/hdWolfi`. Each process rendered three startup-stage frames, opened the locally resolved asset at 1280 × 900 in the default editor layout, and checked valid Vulkan color output on the first and next frames. First-frame timing ends after the workspace render returns. Peak RSS came from GNU time. Shader caches were warm.

For each CPU stage the probe cycled through `HD_WOLFI_GEOMETRY_WORKERS=1,4,8` five times, keeping USD and image decoding settings fixed. The original serial implementation had one concurrency setting. The baseline fence timings varied across runs, so the comparison includes ranges. Koenigsegg used material fallbacks. Texture and subset correctness were checked separately.

## Correctness

Five targeted Release CTests passed in both the benchmark build and the separate 26.08 Release tree. They covered Hydra integration and headless rendering, engine culling, engine rendering, and CPU geometry and batch records. Coverage includes cache sharing, UV changes, failed upload and retry, forced batch splits, mirrored transforms, tangent generation, and picking IDs.

The OpenUSD 26.08 textured surface viewport test passed at one, four, and eight workers. The checker, blue texture, and material-subset PNGs were byte-identical across all three settings with the viewport timing overlay disabled.
