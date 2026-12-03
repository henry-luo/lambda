// D9.5.6v2: three normals compare parametric MToon rim pixels with three-vrm.
import s: lambda.scene
fn tile(x, normal, textured = false, mix = 0) element => <mesh position:[x,0,0],
    <geometry type:'buffer',positions:[-0.5,-0.5,0, 0.5,-0.5,0, 0.5,0.5,0, -0.5,0.5,0],
        normals:[*normal,*normal,*normal,*normal],uvs:[0,0,1,0,1,1,0,1],indices:[0,1,2,0,2,3]>
    <material type:'standard',color:"#000000",mtoon:true,'mtoon-rim':"#00ff00",'mtoon-rim-mix':mix,
        'mtoon-rim-power':1.0,'mtoon-rim-lift':0.0,
        *:(if (textured) {'mtoon-rim-texture':"rim"} else {})>>;
<html <head <style "html,body{margin:0;background:#000}">> <body
    <scene id:"mtoon-rim",width:300,height:100,camera:"camera",background:"#000000",style:"display:block",
        s.camera({id:"camera",type:'orthographic',view_height:2.0,position:[0,0,4]});
        s.light('directional',{color:"#ffffff",intensity:1.0,position:[0,0,5]});
        s.resources([s.texture("test/scene3d/assets/vrm/mtoon-shade.png",{id:"rim"})]);
        *[tile(-2,[0,0,1]),tile(0,[1,0,0],true),tile(2,[0,0,-1],false,1)]>>>
