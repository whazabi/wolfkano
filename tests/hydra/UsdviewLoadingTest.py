"""Run via testusdview against Bistro with either --renderer WOLFI or Storm.

Measures script-load to startup callback, including initial rendering. Supply
LOAD_RESULT to save JSON. Compare with the same USD runtime, backend and scene;
these are single-run startup measurements, not cold-cache disk benchmarks.
"""
import time

_started = time.perf_counter()


def testUsdviewInputFunction(appController):
    import json
    import os

    view = appController._stageView
    result = {
        'startup_ms': (time.perf_counter() - _started) * 1000,
        'viewport': [view.width(), view.height()],
        'stats': dict(view._renderer.GetRenderStats()),
    }
    stats = result['stats']
    if 'wolfiTexturePeakWorkingBytes' in stats:
        assert stats['wolfiTexturePeakWorkingBytes'] <= max(
            stats['wolfiTextureWorkingBudgetBytes'], stats['wolfiTextureLargestWorkingBytes'])
    with open(os.environ.get('LOAD_RESULT', '/tmp/wolfi-loading.json'), 'w') as output:
        json.dump(result, output, indent=2)
    print('LOAD_RESULT', result, flush=True)
