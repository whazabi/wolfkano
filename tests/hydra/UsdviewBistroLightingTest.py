"""Opt-in testusdview Bistro exposure, fallback-switch and static-SSAO regression.

Use the local Bistro USD and the matching build-tree plugin. Captures and JSON
are written under /tmp/wolfi-bistro-fixed-* and /tmp/wolfi-bistro-lighting-fixed.json.
"""

def testUsdviewInputFunction(appController):
    import json
    from pxr import UsdGeom, UsdLux, Gf
    stage=appController._dataModel.stage
    view=appController._stageView
    appController._dataModel.viewSettings.ambientLightOnly=False
    renderer=view._renderer
    results={'metersPerUnit':UsdGeom.GetStageMetersPerUnit(stage),'cases':{}}
    shots={}
    def shot(label):
        view.updateGL()
        appController._processEvents(iterations=6,waitForConvergence=True)
        image=appController.GrabViewportShot()
        image.save('/tmp/wolfi-bistro-fixed-'+label+'.png','PNG')
        shots[label]=image.copy()
        count=white=0
        means=[0,0,0]
        for y in range(image.height()//4,image.height()*3//4):
            for x in range(image.width()//8,image.width()*7//8):
                c=image.pixelColor(x,y)
                rgb=(c.red(),c.green(),c.blue())
                if max(rgb)<30:continue
                count+=1
                white+=min(rgb)>=250
                for i in range(3):means[i]+=rgb[i]
        results['cases'][label]={'non_dark_pixels':count,'white_pixels':white,'white_fraction':white/max(count,1),'mean_non_dark_rgb':[v/max(count,1) for v in means]}
    shot('camera-fallback')
    renderer.SetRendererSetting('wolfi:enableCameraLight',False)
    shot('camera-disabled')
    renderer.SetRendererSetting('wolfi:enableCameraLight',True)
    dome=UsdLux.DomeLight.Define(stage,'/LightingInvestigationDome')
    dome.CreateIntensityAttr(.8)
    shot('dome')
    camera,_=view.resolveCamera()
    point=UsdLux.SphereLight.Define(stage,'/LightingInvestigationPoint')
    point.AddTransformOp().Set(camera.transform)
    point.CreateIntensityAttr(5)
    renderer.SetRendererSetting('wolfi:primaryLight',str(point.GetPath()))
    shot('explicit-intensity-5')
    point.GetIntensityAttr().Set(.000005)
    shot('explicit-intensity-5e-6')
    point.GetIntensityAttr().Set(10000)
    renderer.SetRendererSetting('wolfi:enableSSAO',False)
    shot('ao-disabled')
    renderer.SetRendererSetting('wolfi:enableSSAO',True)
    shot('ao-enabled')
    shot('ao-repeated')
    def difference(a,b):
        changes=total=0
        for y in range(a.height()//4,a.height()*3//4):
            for x in range(a.width()//8,a.width()*7//8):
                ca,cb=a.pixelColor(x,y),b.pixelColor(x,y)
                delta=sum(abs(u-v) for u,v in zip(ca.getRgb()[:3],cb.getRgb()[:3]))
                total+=delta
                changes+=delta>0
        return {'changed_pixels':changes,'sum_rgb_absolute_difference':total}
    results['ssao_effect']=difference(shots['ao-disabled'],shots['ao-enabled'])
    results['ssao_static_repeat']=difference(shots['ao-enabled'],shots['ao-repeated'])
    assert results['cases']['camera-fallback']['white_fraction']<.05, results
    assert results['ssao_effect']['changed_pixels']>0,results
    assert results['ssao_static_repeat']['changed_pixels']==0,results
    with open('/tmp/wolfi-bistro-lighting-fixed.json','w') as f:json.dump(results,f,indent=2)
    print('LIGHTING_INVESTIGATION',results,flush=True)
