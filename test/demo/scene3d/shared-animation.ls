// S12.1.3 / D9.5.6: the document owns the two independent animation controls.
import dom
import runtime: lambda.scene3d.runtime
import navigation: ._navigation

view <animation_controls> { ~.rendered }
on click(evt) {
    let button = dom.closest(evt.target,"button")
    if (button == null) { return 'pass' }
    let action = dom.get_attribute(button,"id")
    if ((not contains(["native-pause","native-play","native-seek","svg-pause","svg-play","svg-seek"],action))^) { return 'pass' }
    let document = dom.root_node(evt.target)
    let scene = dom.get_element_by_id(document,"deformation")
    let svg = dom.get_element_by_id(document,"wave")
    if (action == "native-pause") { runtime.animation_pause(scene)^ }
    else if (action == "native-play") { runtime.animation_play(scene,"bend")^ }
    else if (action == "native-seek") { runtime.animation_seek(scene,1.0)^ }
    else if (action == "svg-pause") { svg.pause_animations()^ }
    else if (action == "svg-play") { svg.unpause_animations()^ }
    else if (action == "svg-seek") { svg.set_current_time(0.5)^ }
    return 'handled'
}

<html <head <meta name:"viewport",content:"width=device-width,initial-scale=1">
    <link rel:"stylesheet",href:"demo.css"><meta charset:"utf-8"><title "Shared animation / Scene3D">
    <style "body{margin:0;background:#101b2a;color:#e8f1ef;font-family:sans-serif}scene3d{display:block;width:400px;max-width:100%;height:auto}svg{display:block;max-width:100%;height:auto;margin-top:16px}p{color:#a4b8ba}">>
    <body apply(<animation_controls rendered:<main class:"scene3d-page",
        navigation.breadcrumbs("Shared animation");
        <h1 "One engine, two painters"><p "Native bone skinning and a relative morph target, alongside SVG/SMIL.">
        <scene3d id:"deformation",width:400,height:260,camera:"camera",background:"#182e41",
            <camera id:"camera",type:"perspective",position:"0 0 4",target:"0 0 0",fov:"55">
            <skeleton id:"rig",position:"-0.85 -0.7 0", <bone id:"base", <bone id:"tip",position:"0 0.7 0">>>
            <mesh id:"ribbon",position:"-0.85 -0.7 0",skeleton:"rig",
                <geometry type:"buffer",positions:"-0.25 0 0  0.25 0 0  0.25 1.4 0  -0.25 1.4 0",indices:"0 1 2 0 2 3",
                    'skin-indices':"0 0 0 0  0 0 0 0  1 0 0 0  1 0 0 0",'skin-weights':"1 0 0 0  1 0 0 0  1 0 0 0  1 0 0 0">
                <material type:"basic",color:"#5ce3c0",side:"double">>
            <mesh id:"morph",position:"0.55 -0.7 0",'morph-weights':"0",
                <geometry type:"buffer",positions:"-0.25 0 0  0.25 0 0  0.25 1.4 0  -0.25 1.4 0",indices:"0 1 2 0 2 3",
                    'morph-positions':"0 0 0  0 0 0  0.85 0 0  0.85 0 0">
                <material type:"basic",color:"#f7c073",side:"double">>
            <'animation-clip' id:"bend",duration:"2",autoplay:"true",
                <'keyframe-track' path:"tip.quaternion",type:"quaternion",times:"0 1 2",values:"0 0 0 1  0 0 0.5 0.8660254038  0 0 0 1">
                <'keyframe-track' path:"morph.morph-weights",type:"vector",times:"0 1 2",values:"0 1 0">>>
        <svg id:"wave",width:400,height:80,viewBox:"0 0 400 80",
            <rect width:400,height:80,fill:"#182e41">
            <circle id:"pulse",cx:35,cy:40,r:15,fill:"#5ce3c0",
                <animate attributeName:"cx",values:"35;365;35",dur:"2s",repeatCount:"indefinite">>>
        <p "The SVG and 3D timelines use the document scheduler and shared numeric sampler. Their adapters retain their own timing rules.">
        <p <button id:"native-pause","Pause 3D"> " " <button id:"native-play","Play 3D"> " "
            <button id:"native-seek","3D at 1 second"> " " <button id:"svg-pause","Pause SVG"> " "
            <button id:"svg-play","Play SVG"> " " <button id:"svg-seek","SVG at 0.5 seconds">>>>)>>
