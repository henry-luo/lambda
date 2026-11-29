import s: lambda.scene3d
import physics: lambda.physics
<html <head <style "html,body{margin:0} scene3d{display:block}">>
 <body (s.scene([
  physics.world({state:'paused'}),
  s.camera({id:"camera",position:[0.0,3.0,6.0],target:[0.0,0.0,0.0]}),
  s.light('ambient',{intensity:1.0}),
  physics.attach(<group id:"actor",
   s.mesh(<geometry type:'box',size:[1.0,1.0,1.0]>,s.material('lambert',{color:"#ff3030"}))>,
   {id:"actor-body",type:'fixed',colliders:[{id:"actor-shape",shape:'box',size:[1.0,1.0,1.0]}]})^
 ],{id:"scene",camera:"camera",width:320,height:240}))>>
