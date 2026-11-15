"""Optional smoke test: run testusdview with the locally converted Bistro USD.

Use a matching Python-enabled USD runtime and the rebuilt WOLFI plugin. This
fixture is not bundled; see build-hydra-2608/bistro-conversion/Bistro_USD.
"""


def testUsdviewInputFunction(appController):
    from pxr import UsdLux

    stage = appController._dataModel.stage
    appController._dataModel.viewSettings.ambientLightOnly = False
    ambient = UsdLux.DomeLight.Define(stage, '/WolfiTestDome')
    ambient.CreateIntensityAttr(.8)
    appController._stageView.updateGL()
    appController._processEvents(iterations=1)
    stats = appController._stageView._renderer.GetRenderStats()
    assert stats['wolfiMaterials'] >= 132, stats
    assert stats['wolfiLights'] >= 1, stats
    assert stats['wolfiMeshes'] >= 1296, stats
    appController.GrabViewportShot().save('/tmp/wolfi-bistro-materials.png', 'PNG')
    print('PASS: Bistro material/light ingestion and viewport draw', stats)
