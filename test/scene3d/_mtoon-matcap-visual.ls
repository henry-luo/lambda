// D9.5.6v2: view-space MatCap coordinates do not depend on mesh UVs.
import s: lambda.scene
fn tile(x, normal) element => <mesh position:[x,0,0],
    <geometry type:'buffer',positions:[-0.5,-0.5,0, 0.5,-0.5,0, 0.5,0.5,0, -0.5,0.5,0],
        normals:[*normal,*normal,*normal,*normal],indices:[0,1,2,0,2,3]>
    <material type:'standard',color:"#000000",mtoon:true,'mtoon-rim-mix':0,
        'mtoon-matcap-texture':"matcap">>;
<html <head <style "html,body{margin:0;background:#000}">> <body
    <scene id:"mtoon-matcap",width:300,height:100,camera:"camera",background:"#000000",style:"display:block",
        s.camera({id:"camera",type:'orthographic',view_height:2.0,position:[0,0,4]});
        s.resources([s.texture("test/scene3d/assets/fidelity/colors.png",{id:"matcap",'uv-set':1,
            'min-filter':9728,'mag-filter':9728})]);
        *[tile(-2,[0.6,0.2,0.7745966692]),tile(0,[0.2,0.6,0.7745966692]),tile(2,[-0.6,-0.6,0.5291502622])]>>>
