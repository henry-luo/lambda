// RI-284: the replacement is in the DOM but must also acquire a native viewport.
import dom
import s: lambda.scene3d
import scene_dom: lambda.scene3d.dom

fn scene(id) element^ => s.scene([
    s.camera({id: "cam-" ++ id, position: [4.0, 3.0, 5.0], target: [0.0, 0.0, 0.0]}),
    s.light('hemisphere', {intensity: 1.0}),
    s.mesh(s.box([1.0, 1.0, 1.0], {id: "g-" ++ id}), s.material('standard', {id: "m-" ++ id, color: "#ff0000"}))^
], {id: id, camera: "cam-" ++ id, width: 600, height: 400})

view <app> { ~.tree }
on click(evt) {
    let root = dom.root_node(evt.target)
    let host = dom.get_element_by_id(root, "stage")
    dom.remove_child(host, dom.get_element_by_id(root, "one"))
    scene_dom.mount(host, scene("two")^)
    return 'handled'
}

<html <head <style "scene3d{display:block;width:600px;height:400px}">>
    <body apply(<app tree: <div <button id: "swap", "swap"> <div id: "stage", scene("one")^>>>)>>
