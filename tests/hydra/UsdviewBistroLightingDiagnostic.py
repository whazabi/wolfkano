def testUsdviewInputFunction(appController):
    import json
    from pxr import UsdGeom, UsdLux, Gf
    stage=appController._dataModel.stage
    view=appController._stageView
    appController._dataModel.viewSettings.ambientLightOnly=False
    renderer=view._renderer
    results={'metersPerUnit':UsdGeom.GetStageMetersPerUnit(stage),'cases':{}}
    def shot(label):
        view.updateGL()
        appController._processEvents(iterations=6,waitForConvergence=True)
        image=appController.GrabViewportShot()
        image.save('/tmp/wolfi-bistro-light-'+label+'.png','PNG')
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
    with open('/tmp/wolfi-bistro-lighting-investigation.json','w') as f:json.dump(results,f,indent=2)
    print('LIGHTING_INVESTIGATION',results,flush=True)
