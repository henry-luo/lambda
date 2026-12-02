// Independent fixed-step and collision comparison against three-vrm.
import assert from 'node:assert/strict';
import { resolve, join } from 'node:path';
import { pathToFileURL } from 'node:url';

const [modules] = process.argv.slice(2);
if (!modules) throw new Error('usage: node spring_oracle.mjs <node_modules>');
const root = resolve(modules);
const { Object3D, Vector3 } = await import(pathToFileURL(join(root, 'three/build/three.module.js')));
const { VRMSpringBoneJoint, VRMSpringBoneCollider, VRMSpringBoneColliderShapeSphere,
    VRMSpringBoneColliderShapeCapsule } = await import(pathToFileURL(join(root, '@pixiv/three-vrm-springbone/lib/three-vrm-springbone.module.js')));
function close(actual, expected) {
    assert.equal(actual.length, expected.length);
    actual.forEach((value, i) => assert.ok(Math.abs(value - expected[i]) < 1e-6));
}
function run(rotated, shape, expected) {
    const scene = new Object3D(), bone = new Object3D(), child = new Object3D();
    scene.add(bone); bone.add(child); child.position.set(0, 1, 0);
    if (rotated) { scene.position.set(1, 2, 3); scene.rotation.y = Math.PI / 2; bone.rotation.z = Math.PI / 4; }
    const groups = [];
    if (shape) {
        const collider = new VRMSpringBoneCollider(shape); scene.add(collider);
        scene.updateMatrixWorld(true); collider.updateWorldMatrix(true, false); groups.push({colliders:[collider]});
    }
    scene.updateMatrixWorld(true);
    const joint = new VRMSpringBoneJoint(bone, child, {hitRadius:shape ? 0.1 : 0, stiffness:1,
        dragForce:0.5, gravityDir:new Vector3(1, 0, 0), gravityPower:2}, groups);
    joint.setInitState();
    for (const [tail, rotation] of expected) {
        joint.update(0.1); scene.updateMatrixWorld(true);
        close(joint._currentTail.toArray(), tail);
        if (rotation) close(bone.quaternion.toArray(), rotation);
    }
}
run(false, null, [
    [[0.17888543819998318,0.9838699100999075,0], [0,0,-0.08980559531591707,0.9959593139531121]],
    [[0.3991467573829965,0.916887051970219,0], [0,0,-0.2038540507689029,0.9790012900834756]]
]);
run(true, null, [
    [[1.1788854381999831,2.6957010852370433,3.6957010852370433], [0.08296955141736741,0.03436711346108543,0.3811371287595569,0.920146425375263]],
    [[1.3991467573829965,2.6483370520302842,3.6483370520302842], [0.18833658512490636,0.07801156784977112,0.37464757397899545,0.904479254210268]]
]);
const sphere = new VRMSpringBoneColliderShapeSphere({offset:new Vector3(0.2,0.9,0),radius:0.2});
const capsule = new VRMSpringBoneColliderShapeCapsule({offset:new Vector3(0.2,0.9,-0.2),tail:new Vector3(0.2,0.9,0.2),radius:0.2});
for (const shape of [sphere, capsule]) run(false, shape, [[[0.10584002098611481,0.9943831705925331,0], null]]);
console.log('three-vrm: spring tails, rotations, transformed rest frames, sphere and capsule collisions match');
// Compare moving, rotating center space without changing the world-space gravity direction.
{
    const center = new Object3D(), bone = new Object3D(), child = new Object3D();
    center.add(bone); bone.add(child); child.position.y = 1; center.updateMatrixWorld(true);
    const joint = new VRMSpringBoneJoint(bone, child, {stiffness:1, dragForce:0.5,
        gravityDir:new Vector3(1,0,0), gravityPower:2}, []);
    joint.center = center; joint.setInitState();
    for (const [x, angle, world, rotation] of [
        [0, 0, [0.17888543819998318,0.9838699100999075,0], [0,0,-0.08980559531591707,0.9959593139531121]],
        [1, Math.PI/2, [0.04386870884810401,0.29293848173329573,0], [0,0,-0.14810251322665666,0.988972014556503]],
        [2, Math.PI/3, [1.460838496602959,0.8422023944721615,0], [0,0,-0.2366128103880596,0.9716040232318226]]]) {
        center.position.x = x; center.rotation.z = angle; center.updateMatrixWorld(true);
        joint.update(0.1); center.updateMatrixWorld(true);
        close(joint._currentTail.clone().applyMatrix4(center.matrixWorld).toArray(), world);
        close(bone.quaternion.toArray(), rotation);
    }
    console.log('three-vrm: translated and rotated center-space spring reference matches');
}
// Compare two dependent joints with each parent applied before its child.
{
    const scene = new Object3D(), first = new Object3D(), second = new Object3D(), tail = new Object3D();
    scene.add(first); first.add(second); second.add(tail); second.position.y = 1; tail.position.y = 1;
    scene.updateMatrixWorld(true);
    const settings = {stiffness:1, dragForce:0.5, gravityDir:new Vector3(1,0,0), gravityPower:2};
    const a = new VRMSpringBoneJoint(first, second, settings, []);
    const b = new VRMSpringBoneJoint(second, tail, settings, []);
    a.setInitState(); b.setInitState();
    for (const [qa, qb] of [
        [[0,0,-0.08980559531591707,0.9959593139531121], [0,0,0.07237279868527376,0.9973776506471663]],
        [[0,0,-0.2038540507689029,0.9790012900834756], [0,0,0.13507466354530434,0.9908354228973261]]]) {
        a.update(0.1); first.updateMatrixWorld(true); b.update(0.1); scene.updateMatrixWorld(true);
        close(first.quaternion.toArray(), qa); close(second.quaternion.toArray(), qb);
    }
    console.log('three-vrm: ordered two-joint spring rotations match');
}
