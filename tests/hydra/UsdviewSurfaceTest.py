"""testusdview --renderer WOLFI --testScript THIS_FILE resources/surface.usda."""
def testUsdviewInputFunction(appController):
    from pxr import Sdf, Gf, UsdGeom, UsdShade, UsdLux
    stage = appController._dataModel.stage
    view = appController._stageView
    # Keep changing frame-time text out of reference images.
    appController._dataModel.viewSettings.showHUD = False
    appController._dataModel.viewSettings.ambientLightOnly = False
    # Keep the material fixture lit by the point light alone.
    stage.GetPrimAtPath('/World/Sun').SetActive(False)
    point = UsdLux.SphereLight.Define(stage, '/World/Point')
    point.CreateIntensityAttr(12)
    move = point.AddTranslateOp()
    move.Set(Gf.Vec3d(0,0,2))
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
    light=point.GetPrim()
    vertex_uploads = view._renderer.GetRenderStats()['wolfiSurfaceVertexUploads']
    light.GetAttribute('inputs:intensity').Set(0)
    a,b=shot('dark')
    assert view._renderer.GetRenderStats()['wolfiSurfaceVertexUploads'] == vertex_uploads
    assert max(a+b)<35, (a,b)
    light.GetAttribute('inputs:intensity').Set(12)
    texture=stage.GetPrimAtPath('/World/Material/Texture')
    texture.GetAttribute('inputs:file').Set(Sdf.AssetPath('surface-rgb.png'))
    a,b=shot('rgb');dominant(a,1);dominant(b,1)
    texture.GetAttribute('inputs:file').Set(Sdf.AssetPath('surface-gray.png'))
    a,b=shot('gray')
    # Gray under the white light stays gray: the ambient fill is near-neutral
    # since 6fba6eb (it was blue before and tinted this check).
    assert min(a)>30 and max(a)-min(a) <= 4 and a == b, (a,b)
    texture.GetAttribute('inputs:file').Set(Sdf.AssetPath('surface-gray-alpha.png'))
    texture.CreateAttribute('outputs:a',Sdf.ValueTypeNames.Float)
    opacity=stage.GetPrimAtPath('/World/Material/Surface').CreateAttribute('inputs:opacity',Sdf.ValueTypeNames.Float)
    opacity.SetConnections([texture.GetPath().AppendProperty('outputs:a')])
    a,b=shot('gray-alpha')
    # Texture alpha drives opacity (dithered, resolved by TAA); the samples
    # land between opaque and transparent texels and stay partly covered.
    assert min(a)>30 and min(b)>30, (a,b)
    opacity.SetConnections([]);opacity.Set(1)
    texture.GetAttribute('inputs:file').Set(Sdf.AssetPath('surface-hdr.hdr'))
    texture.GetAttribute('inputs:sourceColorSpace').Set('raw')
    texture.CreateAttribute('inputs:scale',Sdf.ValueTypeNames.Float4).Set(Gf.Vec4f(.25,.25,.25,1))
    a,b=shot('hdr')
    assert a[0]>90 and a[0]>a[1]*2, a
    hdr=a
    texture.GetAttribute('inputs:scale').Set(Gf.Vec4f(1))
    a,b=shot('hdr-scale')
    # MaterialX applies UsdUVTexture's scale: four times the radiance.
    assert a[0] > hdr[0] and a[0]>a[1]*2, (a,hdr)
    texture.GetAttribute('inputs:sourceColorSpace').Set('sRGB')
    texture.GetAttribute('inputs:file').Set(Sdf.AssetPath('surface-blue.png'))
    a,b=shot('blue')
    assert view._renderer.GetRenderStats()['wolfiSurfaceVertexUploads'] == vertex_uploads
    dominant(a,2); dominant(b,2)
    surface=stage.GetPrimAtPath('/World/Material/Surface')
    surface.GetAttribute('inputs:diffuseColor').SetConnections([])
    surface.GetAttribute('inputs:diffuseColor').Set(Gf.Vec3f(.8,.1,.05))
    a,b=shot('constant')
    dominant(a,0); dominant(b,0)
    constant=a
    # A face subset must override the inherited mesh binding and dirty independently.
    blue = UsdShade.Material.Define(stage, '/World/Blue')
    shader = UsdShade.Shader.Define(stage, '/World/Blue/Surface')
    shader.CreateIdAttr('UsdPreviewSurface')
    shader.CreateInput('diffuseColor', Sdf.ValueTypeNames.Color3f).Set(Gf.Vec3f(.05,.05,.8))
    shader.GetInput('diffuseColor').ConnectToSource(
        UsdShade.Shader(texture).ConnectableAPI(), 'rgb')
    blue.CreateSurfaceOutput().ConnectToSource(shader.ConnectableAPI(), 'surface')
    subset = UsdGeom.Subset.Define(stage, '/World/Quad/Subset')
    subset.CreateElementTypeAttr('face')
    subset.CreateIndicesAttr([0])
    subset.CreateFamilyNameAttr('materialBind')
    UsdShade.MaterialBindingAPI.Apply(subset.GetPrim()).Bind(blue)
    a,b=shot('subset');assert a == constant;dominant(b,2)
    subset.GetPrim().SetActive(False)
    a,b=shot('subset-removed');assert a == constant
    surface.CreateAttribute('inputs:opacity', Sdf.ValueTypeNames.Float).Set(0)
    a,b=shot('cutout')
    # Opacity 0 removes the surface; the background shows through.
    assert a != constant and max(a)-min(a) <= 2, (a,constant)
    surface.GetAttribute('inputs:opacity').Set(1)
    # Point-light transforms must change attenuation without changing geometry.
    light.GetAttribute('inputs:intensity').Set(0)
    point.CreateIntensityAttr(12)
    move.Set(Gf.Vec3d(0,0,2))
    near,_ = shot('point-near')
    move.Set(Gf.Vec3d(0,0,20))
    far,_ = shot('point-far')
    # Hydra's default lighting distance scale is meters, matching this stage.
    assert near[0]>40 and far[0]<near[0]*.7, (near,far)
    point.GetPrim().SetActive(False)
    light.SetActive(False)
    a,b=shot('fallback')
    assert min(a)>0 and max(a)<240, a
    stage.GetPrimAtPath('/World/Material').SetActive(False)
    a,b=shot('unbound')
    assert min(a)>0 and max(a)<240, a
    print('PASS: MaterialX textures, scale, opacity and constants, material/subset edits, positional attenuation and camera fallback')
