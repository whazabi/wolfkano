# HdWolfi resource synchronization optimization plan

Start with CPU parallelism in geometry batching. On Koenigsegg Ragnarok, baseline resource synchronization took **4.45 s**. A separate debugger run measured **2.89 s** in `BuildBindlessBatches` and **1.26 s** across 628 `BuildGeometry` calls. The debugger timings include breakpoint overhead and establish the order of work. [Benchmark report](usd-performance-problems.md#koenigsegg-ragnarok-first-frame-evaluation-with-hdwolfi)

## Ranked changes

1. **Preallocate the batch buffers and fill them in parallel.** Plan draw order, material indices, picking IDs, and batch boundaries on the renderer thread. Allocate the final vertex and index arrays once per batch. Give a bounded CPU worker pool disjoint ranges to fill with transformed vertices and indices. Split very large mesh groups across workers so they can use multiple cores. This targets the largest measured cost and avoids repeated vector growth. [Batch construction](../whazabi_renderer/src/engine/Renderer.cpp#L626)
2. **Parallelize preparation of uncached geometry.** Resolve cache hits and deduplicate misses before dispatching work. Let workers expand mesh corners, generate tangents, and compute bounds from read-only inputs. Publish completed geometry and update renderer caches on the renderer thread. [Geometry preparation](../whazabi_renderer/src/engine/Renderer.cpp#L484)
3. **Measure upload waits, then overlap uploads with CPU work if they remain significant.** The debugger measured about **373 ms** across four copy flushes, some inside the batching interval. Each immediate submission waits for completion. If those waits remain material after the CPU changes, use a bounded pool of staging buffers and recycle each only after its fence signals. Keep recording and submission on the renderer thread, with an explicit dependency before the first draw uses the uploaded buffers. [Immediate submission](../whazabi_renderer/src/hydra/EngineAdapter.cpp#L170) · [Vulkan threading guide](https://docs.vulkan.org/guide/latest/threading.html)

## Validation

Benchmark each change separately in Release on Koenigsegg with one, four, and eight CPU workers. Measure resource synchronization, first-frame latency, peak memory, and upload wait time. Check that batch contents, material bindings, culling, and picking match the single-threaded path. Include a textured scene because HdWolfi rendered Koenigsegg with material fallbacks, and run the existing Hydra integration and engine culling tests.
