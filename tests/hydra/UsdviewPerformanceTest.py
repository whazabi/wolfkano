"""Controlled Bistro benchmark through testusdview.

Select the plugin directly with PXR_PLUGINPATH_NAME. Set WOLFI_BENCHMARK_OUTPUT
for JSON results, WOLFI_BENCHMARK_FRAMES for samples per phase, and optionally
WOLFI_BENCHMARK_SIZE to WIDTHxHEIGHT in physical pixels. WOLFI_BENCHMARK_NVTX
labels the two measured intervals for Nsight Systems.
"""
import time

_startup = time.perf_counter()


def testUsdviewInputFunction(appController):
    import ctypes
    import json
    import os
    import statistics

    from pxr import UsdLux

    startup_ms = (time.perf_counter() - _startup) * 1000
    warmup_start = time.perf_counter()
    view = appController._stageView
    appController._dataModel.viewSettings.ambientLightOnly = False
    ambient = UsdLux.DomeLight.Define(appController._dataModel.stage, '/WolfiBenchmarkDome')
    ambient.CreateIntensityAttr(.8)
    viewport_size = os.environ.get('WOLFI_BENCHMARK_SIZE')
    if viewport_size:
        view.SetPhysicalWindowSize(*map(int, viewport_size.split('x')))
    appController._processEvents(iterations=8, waitForConvergence=True)
    frame_count = int(os.environ.get('WOLFI_BENCHMARK_FRAMES', '60'))
    assert frame_count >= 2
    nvtx = ctypes.CDLL('libnvToolsExt.so.1') if os.environ.get('WOLFI_BENCHMARK_NVTX') else None
    if nvtx:
        nvtx.nvtxRangePushA.argtypes = [ctypes.c_char_p]

    def frames(move, count, label=None):
        samples = []
        if nvtx and label:
            nvtx.nvtxRangePushA(label)
        try:
            for _ in range(count):
                if move:
                    view._dataModel.viewSettings.freeCamera.Tumble(1, 0)
                start = time.perf_counter()
                view.updateGL()
                appController._processEvents(iterations=1)
                samples.append((time.perf_counter() - start) * 1000)
        finally:
            if nvtx and label:
                nvtx.nvtxRangePop()
        return samples

    frames(False, 12)
    warmup_ms = (time.perf_counter() - warmup_start) * 1000
    before = dict(view._renderer.GetRenderStats())
    stationary = frames(False, frame_count, b'WOLFI static viewport')
    moving = frames(True, frame_count, b'WOLFI moving viewport')
    after = dict(view._renderer.GetRenderStats())

    def p95(samples):
        return statistics.quantiles(samples, n=100, method='inclusive')[94]

    result = {
        'startup_to_callback_ms': startup_ms, 'warmup_setup_ms': warmup_ms,
        'stationary_ms': stationary, 'moving_ms': moving,
        'stationary_median_ms': statistics.median(stationary),
        'stationary_p95_ms': p95(stationary), 'moving_median_ms': statistics.median(moving),
        'moving_p95_ms': p95(moving), 'before': before, 'after': after,
        'viewport': list(view.GetPhysicalWindowSize()),
    }
    if 'wolfiSurfaceVertexUploads' in before:
        for key in ('wolfiSurfaceVertexUploads', 'wolfiBindingUpdates', 'wolfiSurfaceParameterUploads'):
            assert before[key] == after[key], (key, before[key], after[key])
    for key in ('wolfiPresentationCopies', 'wolfiPresentationStaging', 'wolfiPresentationWaits',
                'wolfiSharedImageImports', 'wolfiRenderSlotWaits'):
        if key in before:
            result.setdefault('presentation_deltas', {})[key] = after[key] - before[key]
    path = os.environ.get('WOLFI_BENCHMARK_OUTPUT', '/tmp/wolfi-performance.json')
    with open(path, 'w') as f:
        json.dump(result, f, indent=2)
    if os.environ.get('WOLFI_BENCHMARK_SCREENSHOT'):
        appController.GrabViewportShot().save(os.environ['WOLFI_BENCHMARK_SCREENSHOT'], 'PNG')
    print(f'BENCHMARK {after.get("wolfiPresentationMode", "unknown")} {result["viewport"]} '
          f'static {result["stationary_median_ms"]:.2f}/{result["stationary_p95_ms"]:.2f} ms, '
          f'moving {result["moving_median_ms"]:.2f}/{result["moving_p95_ms"]:.2f} ms', flush=True)
