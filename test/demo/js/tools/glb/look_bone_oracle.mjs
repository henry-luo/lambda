// Compare rest-relative VRM eye rotations and record the asymmetric pitch mapping.
import assert from 'node:assert/strict';
import { resolve, join } from 'node:path';
import { pathToFileURL } from 'node:url';
const [modules] = process.argv.slice(2);
if (!modules) throw new Error('usage: node look_bone_oracle.mjs <node_modules>');
const root = resolve(modules);
const { Object3D } = await import(pathToFileURL(join(root, 'three/build/three.module.js')));
const { VRMLookAtBoneApplier, VRMLookAtRangeMap } = await import(pathToFileURL(join(root, '@pixiv/three-vrm-core/lib/three-vrm-core.module.js')));
const parent = new Object3D(), left = new Object3D(), right = new Object3D();
const normalized = {leftEye:new Object3D(), rightEye:new Object3D()};
parent.rotation.y = 0.3; parent.add(left); parent.add(right);
left.rotation.z = 0.2; right.rotation.z = -0.1; parent.updateMatrixWorld(true);
const eyes = {leftEye:left, rightEye:right};
const humanoid = {getRawBoneNode:name => eyes[name], getNormalizedBoneNode:name => normalized[name]};
const maps = [[90,20],[90,40],[90,30],[90,30]].map(([input,output]) => new VRMLookAtRangeMap(input,output));
const gaze = new VRMLookAtBoneApplier(humanoid,...maps);
gaze.applyYawPitch(30,15);
const expected = [[0.054250582262974335,0.1111215432769363,0.10698972743872773,0.9865404579470965],
    [0.03939401095250599,0.0601335190992469,-0.03941454065525776,0.9966336166148266]];
[left,right].forEach((eye, i) => eye.quaternion.toArray().forEach((value,j) =>
    assert.ok(Math.abs(value-expected[i][j]) < 1e-6)));
console.log('three-vrm: rest-relative eye rotations match for symmetric vertical ranges');
// three-vrm 3.5.5 selects its vertical-up map for positive bone pitch; the VRM 1.0 table selects down.
const directParent = new Object3D(), directEye = new Object3D(), directNormalized = new Object3D();
directParent.add(directEye); directParent.updateMatrixWorld(true);
const oneEye = {getRawBoneNode:name => name === 'leftEye' ? directEye : null,
    getNormalizedBoneNode:name => name === 'leftEye' ? directNormalized : null};
const asymmetric = [new VRMLookAtRangeMap(90,20),new VRMLookAtRangeMap(90,40),
    new VRMLookAtRangeMap(90,60),new VRMLookAtRangeMap(90,10)];
new VRMLookAtBoneApplier(oneEye,...asymmetric).applyYawPitch(0,45);
assert.ok(Math.abs(directEye.quaternion.x - Math.sin(5*Math.PI/180/2)) < 1e-6);
console.log('three-vrm 3.5.5: positive bone pitch uses the vertical-up range (VRM 1.0 specifies down)');
