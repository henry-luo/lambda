// a full skin palette keeps an animated non-joint ancestor after GLB round-trip.
import s: lambda.scene

let bones = [for (i in 0 to 255) <bone id:"joint-" ++ string(i)>]
let rig = <skeleton id:"rig", *bones>
let geometry = s.geometry([-0.6,-0.4,0.0, 0.6,-0.4,0.0, 0.0,0.5,0.0], {
    'skin-indices':[0,0,0,0, 0,0,0,0, 0,0,0,0],
    'skin-weights':[1.0,0.0,0.0,0.0, 1.0,0.0,0.0,0.0, 1.0,0.0,0.0,0.0]})
let mesh = s.mesh(geometry, s.material('basic', {color:"#ff0000",side:'double'}), {skeleton:"rig"})^
let track = s.track("rig.position", [0.0,1.0], [0.0,0.0,0.0, 0.7,0.0,0.0], 'vector')^
let clip = s.clip("move", [track], {duration:2.0})^
let bytes = format(s.scene([rig, mesh, clip]), 'glb')^
let imported = s.load(bytes, {id:"imported", clip:"move", autoplay:true})^
let viewport = s.normalize(s.scene([s.camera({id:"camera",position:[0.0,0.0,3.0]}), imported],
    {id:"skin-limit", camera:"camera", width:256, height:128, background:"#ffffff"}))^;
<html <head <style "html,body{margin:0}">> <body viewport>>
