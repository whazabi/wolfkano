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
    for name in ('wolfi:enableSSAO', 'wolfi:enableShadows'):
        assert not engine.GetRendererSetting(name)
        engine.SetRendererSetting(name, True)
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
    print('PASS: shared deferred renderer, optional SSAO/shadows/culling and retained geometry')
