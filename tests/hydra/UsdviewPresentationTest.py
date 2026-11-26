"""Run with testusdview --renderer WOLFI --testScript THIS_FILE viewport-quad.usda.

Requires the Python-enabled USD runtime, Qt/GL context and Vulkan device.
Select the build-tree plugin directly in PXR_PLUGINPATH_NAME; installed launchers
may prepend an older installed plugin. Use tests/hydra/resources/viewport-quad.usda as the scene fixture.
"""


def assert_depth_compositing(app, view):
    from OpenGL import GL
    from OpenGL.GL import shaders

    view.makeCurrent()
    program = shaders.compileProgram(
        shaders.compileShader('''#version 330
            uniform float depth;
            void main() {
                vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
                gl_Position = vec4(p * 2.0 - 1.0, depth * 2.0 - 1.0, 1.0);
            }''', GL.GL_VERTEX_SHADER),
        shaders.compileShader('''#version 330
            out vec4 color;
            void main() { color = vec4(1, 0, 1, 1); }''', GL.GL_FRAGMENT_SHADER))
    vao = GL.glGenVertexArrays(1)
    depth = GL.glGetUniformLocation(program, 'depth')
    original_draw_axis = view.DrawAxis
    drawn = False

    def draw_overlay(_):
        nonlocal drawn
        width, height = view.GetPhysicalWindowSize()
        viewport = GL.glGetIntegerv(GL.GL_VIEWPORT)
        previous_program = GL.glGetIntegerv(GL.GL_CURRENT_PROGRAM)
        previous_vao = GL.glGetIntegerv(GL.GL_VERTEX_ARRAY_BINDING)
        previous_depth_func = GL.glGetIntegerv(GL.GL_DEPTH_FUNC)
        previous_depth_mask = GL.glGetBooleanv(GL.GL_DEPTH_WRITEMASK)
        enabled = {flag: GL.glIsEnabled(flag)
                   for flag in (GL.GL_DEPTH_TEST, GL.GL_BLEND, GL.GL_CULL_FACE)}
        try:
            GL.glUseProgram(program)
            GL.glBindVertexArray(vao)
            GL.glEnable(GL.GL_DEPTH_TEST)
            GL.glDisable(GL.GL_BLEND)
            GL.glDisable(GL.GL_CULL_FACE)
            GL.glDepthFunc(GL.GL_LESS)
            GL.glDepthMask(GL.GL_FALSE)
            # The far overlay crosses the empty background and the quad. The
            # nearer overlay is drawn over a different part of the quad.
            for x, y, z in ((.1, .1, .999999), (.4, .4, .999999), (.6, .4, .01)):
                GL.glViewport(int(width * x) - 5, int(height * (1 - y)) - 5, 11, 11)
                GL.glUniform1f(depth, z)
                GL.glDrawArrays(GL.GL_TRIANGLES, 0, 3)
            drawn = True
        finally:
            GL.glViewport(*viewport)
            GL.glUseProgram(previous_program)
            GL.glBindVertexArray(previous_vao)
            GL.glDepthFunc(previous_depth_func)
            GL.glDepthMask(previous_depth_mask)
            for flag, was_enabled in enabled.items():
                (GL.glEnable if was_enabled else GL.glDisable)(flag)

    try:
        view.DrawAxis = draw_overlay
        view.updateGL()
        app._processEvents(iterations=8, waitForConvergence=True)
        shot = app.GrabViewportShot()
        assert drawn, 'viewport did not draw the depth overlay'

        def pixel(x, y):
            return shot.pixelColor(int(shot.width() * x), int(shot.height() * y)).getRgb()[:3]

        behind_background, behind_quad, in_front = pixel(.1, .1), pixel(.4, .4), pixel(.6, .4)
        assert behind_background == (255, 0, 255), behind_background
        assert behind_quad[2] > 20 and max(behind_quad) < 240, behind_quad
        assert in_front == (255, 0, 255), in_front
    finally:
        view.DrawAxis = original_draw_axis
        view.makeCurrent()
        GL.glDeleteVertexArrays(1, [vao])
        GL.glDeleteProgram(program)


def testUsdviewInputFunction(appController):
    import os

    view = appController._stageView
    # Isolate presentation from usdview's bright generated camera light.
    appController._dataModel.viewSettings.ambientLightOnly = False

    def sample():
        view.updateGL()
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
    stats = view._renderer.GetRenderStats()
    assert stats['wolfiOwnsVulkanDevice'], stats
    mode = stats['wolfiPresentationMode']
    expected_mode = os.environ.get('WOLFI_EXPECT_PRESENTATION')
    assert not expected_mode or mode == expected_mode, (mode, expected_mode)
    if mode == 'direct':
        assert stats['wolfiPresentationCopies'] == stats['wolfiPresentationStaging'] == 0, stats
    elif mode == 'gpu-copy':
        assert stats['wolfiPresentationCopies'] > 0 and stats['wolfiPresentationStaging'] == 0, stats
    elif mode == 'staging':
        assert stats['wolfiPresentationCopies'] == 0 and stats['wolfiPresentationStaging'] > 0, stats
    outputs = stats['wolfiPresentationOutputs']
    assert all(outputs[name]['mode'] == mode and outputs[name]['reason']
               for name in ('color', 'depth')), outputs
    if os.environ.get('WOLFI_EXPECT_PRESENTATION_FAILURE'):
        assert stats['wolfiPresentationFailures'] > 0, stats
        assert all('semaphore rejected' in item['reason'] for item in outputs.values()), outputs
    inject_import_failure = os.environ.get('WOLFI_TEST_FAIL_SHARED_IMPORT')
    if inject_import_failure:
        assert all('import failure forced' in item['reason'] for item in outputs.values()), outputs
        fd_count = len(os.listdir('/proc/self/fd'))
    assert_depth_compositing(appController, view)
    imports = view._renderer.GetRenderStats()['wolfiSharedImageImports']
    for _ in range(5):
        view.updateGL()
        appController._processEvents(iterations=2, waitForConvergence=True)
    assert view._renderer.GetRenderStats()['wolfiSharedImageImports'] == imports
    print('WOLFI presentation mode:', mode)
    uploads = stats['wolfiSurfaceVertexUploads']
    for width, height in ((421, 333), (512, 375), (421, 333)):
        view.SetPhysicalWindowSize(width, height)
        assert_quad()
        assert view._renderer.GetRenderStats()['wolfiSurfaceVertexUploads'] == uploads
    if inject_import_failure:
        assert len(os.listdir('/proc/self/fd')) <= fd_count + 2, 'failed imports leaked descriptors'
    if os.environ.get('WOLFI_TEST_RENDERER_SWITCH'):
        wolfi = view.GetCurrentRendererId()
        assert view.SetRendererPlugin('HdStormRendererPlugin')
        appController._processEvents(iterations=15, waitForConvergence=True)
        assert view.SetRendererPlugin(wolfi)
        assert_quad()
    print('PASS: Vulkan usdview presentation, picking and resize')
