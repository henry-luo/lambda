// D9.5.6: automatic first-person masking updates the mounted skinned geometry.
import dom
import s: lambda.scene
import vrm: lambda.scene.vrm

let avatar = vrm.load("test/scene3d/assets/vrm/avatar-head-skin.vrm", {id:"avatar",autoplay:true})^
let stage = s.normalize(s.scene([
    s.camera({id:"camera",position:[0.0,0.5,4.0],target:[0.0,0.5,0.0]}),
    s.light('ambient',{intensity:1.0}),avatar.scene],
    {id:"world",camera:"camera",width:256,height:256,background:"#ffffff"}))^
view <first_person_test> {
    <div id:"lab", <button id:"first", "First"> <button id:"third", "Third"> stage>
}
on click(evt) {
    let id = dom.get_attribute(evt.target,"id")
    if (id == "first" or id == "third")
        vrm.apply_first_person_visibility(dom.closest(evt.target,"#lab"),avatar,id)^
}
;
<html <head <style "html,body{margin:0}">> <body apply(<first_person_test>)>>
