// The 17 by 6 grid contributes 408 meshes. The room environment adds eight.
// Share geometry and finishes so only the camera changes on a drag (D9.5.6v2).
import s: lambda.scene
import camera: lambda.scene.camera
import viewer: lambda.scene.viewer

let width = 732
let height = 359
let pose = {position: [10.0, 9.0, 10.6], target: [4.5, 0.6, 3.5], fov: 45.0, near: 0.05, far: 200.0}

fn sample(i, j) {
    let h = 0.6 + 0.32 * sin(i * 0.7 + j * 0.9);
    <group position: [4.5 + (i - 8) * 0.55, 0.0, 3.5 + (j - 2.5) * 0.85],
        <mesh geometry: "box", material: "tile", position: [0.0, -0.04, 0.0],
            scale: [0.55, 0.08, 0.85], 'receive-shadow': true>
        <mesh geometry: "box", material: "stone", position: [0.0, h / 2.0, 0.0],
            scale: [0.4, h, 0.4], 'cast-shadow': true, 'receive-shadow': true>
        <mesh geometry: "box", material: "brass", position: [0.0, h + 0.025, 0.0],
            scale: [0.46, 0.05, 0.46], 'cast-shadow': true, 'receive-shadow': true>
        <mesh geometry: "ball", material: "finish-" ++ string(j), position: [0.0, h + 0.31, 0.0],
            scale: [0.52, 0.52, 0.52], 'cast-shadow': true, 'receive-shadow': true>>
}

let grid = s.scene([
    s.camera({id: "cam", *:pose}),
    s.light('ambient', {intensity: 0.12}),
    s.light('directional', {color: "#fff4e2", intensity: 0.75, position: [12.5, 10.0, 9.5],
        target: [4.5, 0.0, 3.5], 'cast-shadow': true, 'shadow-map-size': 2048,
        'shadow-normal-bias': 0.015, 'shadow-softness': 1.5}),
    s.resources([
        s.environment('room', {id: "interior"})^,
        s.box([1.0, 1.0, 1.0], {id: "box"}),
        s.sphere(8, 12, {id: "ball"}),
        s.material('standard', {id: "tile", color: "#c8c0b6", roughness: 0.32}),
        s.material('standard', {id: "stone", color: "#264358", roughness: 0.8}),
        s.material('standard', {id: "brass", color: "#d8a35e", metalness: 1.0, roughness: 0.22}),
        for (j in 0 to 5) s.material('standard', {id: "finish-" ++ string(j),
            color: if (j < 3) "#42958e" else "#d87442", metalness: if (j < 3) 0.0 else 1.0,
            roughness: 0.12 + (j % 3) * 0.35})
    ]),
    for (i in 0 to 16, j in 0 to 5) sample(i, j)
], {id: "grid", camera: "cam", width: width, height: height, background: "#e9eef3",
    environment: "interior", 'environment-intensity': 0.35, 'tone-mapping': 'neutral',
    tabindex: "0", style: "display:block;touch-action:none"});

<html
    <head <style "html,body{margin:0}">>
    <body (viewer.interactive(grid, camera.prepare(pose, width, height)^, null, {}, false)^)>>
