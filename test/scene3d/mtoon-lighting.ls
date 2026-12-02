// D9.5.6v2: three constant normals expose the MToon lit, boundary and shade colors.
import s: lambda.scene

fn tile(x, normal, textured = false) element => <mesh position:[x,0,0],
    <geometry type:'buffer',positions:[-0.5,-0.5,0, 0.5,-0.5,0, 0.5,0.5,0, -0.5,0.5,0],
        normals:[*normal,*normal,*normal,*normal],uvs:[0,0,1,0,1,1,0,1],indices:[0,1,2,0,2,3]>
    <material type:'standard',color:"#ff0000",mtoon:true,'mtoon-shade':"#0000ff",'mtoon-shift':0.0,'mtoon-toony':0.8,
        *:(if (textured) {'mtoon-shade-texture':"shade",'mtoon-shift-texture':"shift",'mtoon-shift-scale':0.2} else {})>>;

<html <head <style "html,body{margin:0;background:#000}">> <body
    <scene id:"mtoon",width:300,height:100,camera:"camera",background:"#000000",style:"display:block",
        s.camera({id:"camera",type:'orthographic',view_height:2.0,position:[0,0,4]});
        s.light('directional',{color:"#ffffff",intensity:1.0,position:[0,0,5]});
        s.resources([s.texture("test/scene3d/assets/vrm/mtoon-shade.png",{id:"shade"}),
            s.texture("test/scene3d/assets/vrm/mtoon-shift.png",{id:"shift"})]);
        *[tile(-2,[0,0,1]),tile(0,[1,0,0],true),tile(2,[0,0,-1])]>>>
