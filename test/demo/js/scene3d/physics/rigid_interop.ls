import rigid: ~~.~~.~~.scene3d.physics.rigid_module
import navigation: ~~.~~.~~.scene3d._navigation

<html
    <head <link rel:"stylesheet",href:"../../../scene3d/demo.css"><title "Lambda physics"><style "body { margin: 24px; background: #171c25; color: #edf2f8; font-family: sans-serif; } scene { display: block; }">>
    <body
        navigation.breadcrumbs("Basic rigid bodies", "../../../scene3d/index.html");
        <h1 "Native rigid-body physics">
        <p "Three boxes fall onto the floor. Physics advances at 120 ticks per second.">
        <p <button id:"play", "Play"> " " <button id:"pause", "Pause"> " "
            <button id:"step", "Step"> " " <button id:"reset", "Reset">>
        <p id:"status", "Playing">
        rigid.scene;
        <script type:"module", "
import { operate } from '../../../scene3d/physics/_control.ls';
globalThis.physicsControl = (request) => {
    globalThis.physicsState = null;
    return operate(document.getElementById('world'), request).then(value => {
        globalThis.physicsState = value;
        document.getElementById('status').textContent = request.operation + (value.tick === undefined ? '' : ' — tick ' + value.tick);
    }).catch(error => {
        document.getElementById('status').textContent = error.message;
        throw error;
    });
};
for (const operation of ['play','pause','reset']) {
    document.getElementById(operation).addEventListener('click', () => physicsControl({operation}));
}
document.getElementById('step').addEventListener('click', () => physicsControl({operation:'step',ticks:1}));
        ">
    >
>
