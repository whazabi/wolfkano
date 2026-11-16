"""Run with testusdview --renderer WOLFI --testScript THIS_FILE wolfi-quad.usda.

Requires the Python-enabled USD runtime, Qt/GL context and Vulkan device.
Select the build-tree plugin directly in PXR_PLUGINPATH_NAME; installed launchers
may prepend an older installed plugin. Use tests/hydra/resources/viewport-quad.usda as the scene fixture.
"""


def testUsdviewInputFunction(appController):
    view = appController._stageView
    # Isolate presentation from usdview's bright generated camera light.
    appController._dataModel.viewSettings.ambientLightOnly = False

    def sample():
        appController._processEvents(iterations=15, waitForConvergence=True)
        image = appController.GrabViewportShot()
        # Avoid axes and HUD: a lit axis alone must not pass this regression.
        return image.pixelColor(image.width() * 2 // 5, image.height() * 2 // 5)

    def assert_quad():
        color = sample()
        # The meter-scale camera fallback must remain visible without clipping.
        assert color.blue() > 20 and max(color.red(), color.green(), color.blue()) < 240, color.getRgb()
        width, height = view.GetPhysicalWindowSize()
        in_bounds, frustum = view.computePickFrustum(width * .4, height * .4)
        hits = view.pick(frustum)
        assert in_bounds and hits and str(hits[0].hitPrimPath) == '/World/Quad', hits

    assert_quad()
    uploads = view._renderer.GetRenderStats()['wolfiSurfaceVertexUploads']
    view.SetPhysicalWindowSize(421, 333)
    assert_quad()
    assert view._renderer.GetRenderStats()['wolfiSurfaceVertexUploads'] == uploads
    print('PASS: Vulkan usdview presentation, picking and resize')
