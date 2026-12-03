// D9.5.6v2: compare world, screen and textured outline widths with three-vrm.
import s: lambda.scene
fn cube(x, mode, texture = false) element => <mesh position:[x,0,0],s.sphere(16,32);
    s.material('standard',{color:"#000000",mtoon:true,'mtoon-outline-mode':mode,'mtoon-outline-width':0.1,
     'mtoon-outline':"#ff0000",'mtoon-outline-mix':0,
     *:(if (texture) {'mtoon-outline-texture':"mask"} else {})})>;
<html <head <style "html,body{margin:0;background:#000}">> <body
    <scene id:"mtoon-outline",width:300,height:100,camera:"camera",background:"#000000",style:"display:block",
        s.camera({id:"camera",type:'orthographic',view_height:2.0,position:[0,0,4]});
        s.resources([s.texture("test/scene3d/assets/vrm/mtoon-shade.png",{id:"mask"})]);
        *[cube(-2,'world'),cube(0,'screen'),cube(2,'world',true)]>>>
