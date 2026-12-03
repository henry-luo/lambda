// D9.5.6v2: transparent MToon depth writes and queue order control overlap.
import s: lambda.scene
fn layer(x, near, zwrite = false, queue = 0) element => <mesh position:[x,0,if (near) 0.2 else 0.0],
    <geometry type:'buffer',positions:[-0.5,-0.5,0, 0.5,-0.5,0, 0.5,0.5,0, -0.5,0.5,0],
        normals:[0,0,1,0,0,1,0,0,1,0,0,1],indices:[0,1,2,0,2,3]>
    <material type:'standard',color:"#000000",mtoon:true,'alpha-mode':'blend','blend-space':'srgb',opacity:0.5,
        'mtoon-rim':if (near) "#00ff00" else "#ff0000",'mtoon-rim-mix':0,
        'mtoon-rim-lift':1,'mtoon-rim-power':1,'mtoon-zwrite':zwrite,'mtoon-queue':queue>>;
<html <head <style "html,body{margin:0;background:#000}">> <body
    <scene id:"mtoon-queue",width:300,height:100,camera:"camera",background:"#000000",style:"display:block",
        s.camera({id:"camera",type:'orthographic',view_height:2.0,position:[0,0,4]});
        layer(-2,true,true); layer(-2,false); layer(0,true); layer(0,false);
        layer(2,true,false,-1); layer(2,false)>>>
