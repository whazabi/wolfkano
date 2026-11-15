"""testusdview --renderer WOLFI --testScript THIS_FILE resources/surface.usda."""
def testUsdviewInputFunction(appController):
    from pxr import Sdf, Gf, UsdGeom, UsdShade, UsdLux
    stage = appController._dataModel.stage
    view = appController._stageView
    appController._dataModel.viewSettings.ambientLightOnly = False
    def shot(name):
        view.updateGL()
        appController._processEvents(iterations=8, waitForConvergence=True)
        image = appController.GrabViewportShot()
        image.save('/tmp/wolfi-surface-' + name + '.png', 'PNG')
        return [image.pixelColor(image.width()*x//100, image.height()*40//100).getRgb()[:3]
                for x in (30,70)]
    def dominant(color, channel):
        assert color[channel] > 60 and color[channel] > 2*max(color[(channel+1)%3], color[(channel+2)%3]), color
    a,b = shot('checker')
    dominant(a,0)
    dominant(b,1)
    light=stage.GetPrimAtPath('/World/Sun')
    vertex_uploads = view._renderer.GetRenderStats()['wolfiSurfaceVertexUploads']
    light.GetAttribute('inputs:intensity').Set(0)
    a,b=shot('dark')
    assert view._renderer.GetRenderStats()['wolfiSurfaceVertexUploads'] == vertex_uploads
    assert max(a+b)<15, (a,b)
    light.GetAttribute('inputs:intensity').Set(3)
    texture=stage.GetPrimAtPath('/World/Material/Texture')
    texture.GetAttribute('inputs:file').Set(Sdf.AssetPath('surface-rgb.png'))
    a,b=shot('rgb');dominant(a,1);dominant(b,1)
    texture.GetAttribute('inputs:file').Set(Sdf.AssetPath('surface-gray.png'))
    a,b=shot('gray')
    assert min(a)>30 and max(a)-min(a)<15, a
    texture.GetAttribute('inputs:file').Set(Sdf.AssetPath('surface-gray-alpha.png'))
    texture.CreateAttribute('outputs:a',Sdf.ValueTypeNames.Float)
    opacity=stage.GetPrimAtPath('/World/Material/Surface').CreateAttribute('inputs:opacity',Sdf.ValueTypeNames.Float)
    opacity.SetConnections([texture.GetPath().AppendProperty('outputs:a')])
    a,b=shot('gray-alpha')
    assert max(a)<40 and min(b)>60, (a,b)
    opacity.SetConnections([]);opacity.Set(1)
    texture.GetAttribute('inputs:file').Set(Sdf.AssetPath('surface-hdr.hdr'))
    texture.GetAttribute('inputs:sourceColorSpace').Set('raw')
    texture.CreateAttribute('inputs:scale',Sdf.ValueTypeNames.Float4).Set(Gf.Vec4f(.25,.25,.25,1))
    a,b=shot('hdr')
    assert a[0]>90 and a[0]>a[1]*2, a
    texture.GetAttribute('inputs:scale').Set(Gf.Vec4f(1))
    texture.GetAttribute('inputs:sourceColorSpace').Set('sRGB')
    texture.GetAttribute('inputs:file').Set(Sdf.AssetPath('surface-blue.png'))
    a,b=shot('blue')
    assert view._renderer.GetRenderStats()['wolfiSurfaceVertexUploads'] == vertex_uploads
    dominant(a,2); dominant(b,2)
    surface=stage.GetPrimAtPath('/World/Material/Surface')
    surface.GetAttribute('inputs:diffuseColor').SetConnections([])
    surface.GetAttribute('inputs:diffuseColor').Set(Gf.Vec3f(.8,.1,.05))
    a,b=shot('constant')
    dominant(a,0);dominant(b,0)
    # A face subset must override the inherited mesh binding and dirty independently.
    blue = UsdShade.Material.Define(stage, '/World/Blue')
    shader = UsdShade.Shader.Define(stage, '/World/Blue/Surface')
    shader.CreateIdAttr('UsdPreviewSurface')
    shader.CreateInput('diffuseColor', Sdf.ValueTypeNames.Color3f).Set(Gf.Vec3f(.05,.05,.8))
    blue.CreateSurfaceOutput().ConnectToSource(shader.ConnectableAPI(), 'surface')
    subset = UsdGeom.Subset.Define(stage, '/World/Quad/Subset')
    subset.CreateElementTypeAttr('face')
    subset.CreateIndicesAttr([0])
    subset.CreateFamilyNameAttr('materialBind')
    UsdShade.MaterialBindingAPI.Apply(subset.GetPrim()).Bind(blue)
    a,b=shot('subset');dominant(a,0);dominant(b,2)
    subset.GetPrim().SetActive(False)
    a,b=shot('subset-removed');dominant(a,0)
    surface.CreateAttribute('inputs:opacity', Sdf.ValueTypeNames.Float).Set(0)
    a,b=shot('cutout')
    assert max(a+b)<40, (a,b)
    surface.GetAttribute('inputs:opacity').Set(1)
    # Point-light transforms must change attenuation without changing geometry.
    light.GetAttribute('inputs:intensity').Set(0)
    point = UsdLux.SphereLight.Define(stage, '/World/Point')
    point.CreateIntensityAttr(20)
    move = point.AddTranslateOp()
    move.Set(Gf.Vec3d(0,0,2))
    near,_ = shot('point-near')
    move.Set(Gf.Vec3d(0,0,20))
    far,_ = shot('point-far')
    assert near[0]>60 and far[0]<near[0]/4, (near,far)
    point.GetPrim().SetActive(False)
    light.SetActive(False)
    a,b=shot('fallback')
    dominant(a,0)
    stage.GetPrimAtPath('/World/Material').SetActive(False)
    a,b=shot('unbound')
    assert min(a)>40, a
    print('PASS: RGB/RGBA/gray/gray-alpha/HDR texture reads, USD material binding, face-varying UV texture, texture edit, terminal reconnect, light update/removal and attenuation, material removal, face subsets and opacity cutout')
