"""Shared-engine effects/settings regression using resources/surface.usda."""
def testUsdviewInputFunction(appController):
    view = appController._stageView
    appController._dataModel.viewSettings.ambientLightOnly = False
    engine = view._renderer

    def draw():
        view.updateGL()
        appController._processEvents(iterations=8, waitForConvergence=True)
        return dict(engine.GetRenderStats())

    before = draw()
    assert before['wolfiDeferredFrames'] > 0
    assert before['wolfiSsaoPasses'] > 0
    assert before['wolfiShadowPasses'] > 0
    assert engine.GetRendererSetting('wolfi:primaryLight') == ''
    assert engine.GetRendererSetting('wolfi:enableCameraLight')
    assert engine.GetRendererSetting('wolfi:metersPerUnit') == 1.0
    for name in ('wolfi:enableSSAO', 'wolfi:enableShadows'):
        assert engine.GetRendererSetting(name)
    engine.SetRendererSetting('wolfi:enableCameraLight', False)
    draw()
    image = appController.GrabViewportShot()
    # Avoid the red world-axis overlay through the center of the quad.
    dark = image.pixelColor(image.width()*3//10, image.height()*4//10)
    assert max(dark.red(), dark.green(), dark.blue()) < 5, dark.getRgb()
    engine.SetRendererSetting('wolfi:enableCameraLight', True)
    engine.SetRendererSetting('wolfi:primaryLight', '/World/Sun')
    draw()  # Distant lights are rejected with a camera-fallback diagnostic.
    engine.SetRendererSetting('wolfi:primaryLight', '')
    effects = draw()
    assert effects['wolfiSsaoPasses'] > before['wolfiSsaoPasses']
    assert effects['wolfiShadowPasses'] > before['wolfiShadowPasses']
    assert effects['wolfiSurfaceVertexUploads'] == before['wolfiSurfaceVertexUploads']
    for name in ('wolfi:enableSSAO', 'wolfi:enableShadows', 'wolfi:enableCulling'):
        engine.SetRendererSetting(name, False)
    after = draw()
    assert after['wolfiSsaoPasses'] == effects['wolfiSsaoPasses']
    assert after['wolfiShadowPasses'] == effects['wolfiShadowPasses']
    assert after['wolfiCullingPasses'] == effects['wolfiCullingPasses']
    assert after['wolfiSurfaceVertexUploads'] == before['wolfiSurfaceVertexUploads']
    print('PASS: default SSAO/shadows, effects toggles and retained geometry')
