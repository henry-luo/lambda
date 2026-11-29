import s: lambda.scene3d
let tile=[-0.9,1.0,-0.3,-0.3,1.0,-0.3,-0.3,1.0,0.3,-0.9,1.0,0.3]
let ground=[-3.0,0.0,-3.0,3.0,0.0,-3.0,3.0,0.0,3.0,-3.0,0.0,3.0]
let rig=<skeleton id:"rig", <bone id:"root", <bone id:"arm",position:[-0.6,1.0,0.0]>>>
let slide=s.clip("slide",[s.track("arm.position",[0.0,1.0],[-0.6,1.0,0.0,0.6,1.0,0.0],'vector')],{autoplay:true,duration:2.0});
<html <head <style "html,body{margin:0;background:#000} scene3d{display:block}">>
 <body (s.scene([
  s.camera({id:"camera",position:[0.0,5.0,4.0],target:[0.0,0.0,0.0],fov:45.0}),
  s.light('ambient',{intensity:0.2}),
  s.light('directional',{position:[2.0,5.0,0.0],target:[0.0,0.0,0.0],'cast-shadow':true,'shadow-map-size':1024}),
  s.mesh(s.geometry(ground,{indices:[0,2,1,0,3,2]}),s.material('lambert',{color:"#ffffff"}),{id:"ground"}),
  <group id:"actor",rig;slide;
   s.mesh(s.geometry(tile,{indices:[0,2,1,0,3,2],'skin-indices':[1,0,0,0,1,0,0,0,1,0,0,0,1,0,0,0],
    'skin-weights':[1.0,0.0,0.0,0.0,1.0,0.0,0.0,0.0,1.0,0.0,0.0,0.0,1.0,0.0,0.0,0.0]}),
    s.material('lambert',{color:"#ff3030",side:'double'}),{id:"tile",skeleton:"rig"})>
 ],{id:"scene",camera:"camera",width:320,height:240}))>>
