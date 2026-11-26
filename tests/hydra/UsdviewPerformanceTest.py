"""Controlled Bistro benchmark through testusdview.

Select the plugin directly with PXR_PLUGINPATH_NAME and set
WOLFI_BENCHMARK_OUTPUT for JSON results. The fixed testusdview viewport and
sample count can be overridden with WOLFI_BENCHMARK_FRAMES.
Loading, shader compilation and initial upload are excluded from the samples.
"""
import time as _benchmark_time
_startup = _benchmark_time.perf_counter()

def testUsdviewInputFunction(appController):
    import time, statistics, json, os
    from pxr import UsdLux
    startup_ms=(time.perf_counter()-_startup)*1000
    warmup_start=time.perf_counter()
    view=appController._stageView
    appController._dataModel.viewSettings.ambientLightOnly=False
    ambient=UsdLux.DomeLight.Define(appController._dataModel.stage, '/WolfiBenchmarkDome')
    ambient.CreateIntensityAttr(.8)
    appController._processEvents(iterations=1)
    frame_count = int(os.environ.get("WOLFI_BENCHMARK_FRAMES", "60"))
    assert frame_count >= 2
    def frames(move):
        samples=[]
        for i in range(frame_count):
            if move:view._dataModel.viewSettings.freeCamera.Tumble(1,0)
            start=time.perf_counter()
            view.updateGL()
            appController._processEvents(iterations=1)
            samples.append((time.perf_counter()-start)*1000)
        return samples
    warmup_ms=(time.perf_counter()-warmup_start)*1000
    before=dict(view._renderer.GetRenderStats())
    stationary=frames(False)
    moving=frames(True)
    after=dict(view._renderer.GetRenderStats())
    def p95(samples):
        return statistics.quantiles(samples, n=100, method='inclusive')[94]
    result={'startup_to_callback_ms':startup_ms,'warmup_setup_ms':warmup_ms,'stationary_ms':stationary,'moving_ms':moving,'moving_median_ms':statistics.median(moving), 'before':before,'after':after}
    result.update(stationary_median_ms=statistics.median(stationary),
                  stationary_p95_ms=p95(stationary), moving_p95_ms=p95(moving))
    if 'wolfiSurfaceVertexUploads' in before:
        for key in ('wolfiSurfaceVertexUploads','wolfiBindingUpdates','wolfiSurfaceParameterUploads'):
            assert before[key] == after[key], (key,before[key],after[key])
    result['viewport']=[view.width(), view.height()]
    path=os.environ.get('WOLFI_BENCHMARK_OUTPUT','/tmp/wolfi-performance.json')
    with open(path,'w') as f:json.dump(result,f,indent=2)
    if os.environ.get('WOLFI_BENCHMARK_SCREENSHOT'):
        appController.GrabViewportShot().save(os.environ['WOLFI_BENCHMARK_SCREENSHOT'], 'PNG')
    print('BENCHMARK',result,flush=True)
