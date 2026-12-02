import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import {resolve, join} from 'node:path';
import {pathToFileURL} from 'node:url';

const [avatarFile, motionFile, modules] = process.argv.slice(2);
if (!avatarFile || !motionFile || !modules) {
    throw new Error('usage: node vrma_spring_oracle.mjs <avatar.vrm> <motion.vrma> <node_modules>');
}
const root = resolve(modules);
const {GLTFLoader} = await import(pathToFileURL(join(root, 'three/examples/jsm/loaders/GLTFLoader.js')));
const {AnimationMixer} = await import(pathToFileURL(join(root, 'three/build/three.module.js')));
const {VRMLoaderPlugin} = await import(pathToFileURL(join(root, '@pixiv/three-vrm/lib/three-vrm.module.js')));
const {VRMAnimationLoaderPlugin, createVRMAnimationClip} = await import(
    pathToFileURL(join(root, '@pixiv/three-vrm-animation/lib/three-vrm-animation.module.js')));
globalThis.self = globalThis;
globalThis.ProgressEvent ??= class ProgressEvent { constructor(type, options) { this.type = type; Object.assign(this, options); } };
globalThis.createImageBitmap ??= async () => ({width: 2, height: 2, close() {}});
async function load(path, plugin) {
    const bytes = await readFile(path);
    const loader = new GLTFLoader();
    loader.register(parser => new plugin(parser));
    return loader.parseAsync(bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.byteLength), '');
}
const animation = (await load(motionFile, VRMAnimationLoaderPlugin)).userData.vrmAnimations[0];
const vrm = (await load(avatarFile, VRMLoaderPlugin)).userData.vrm;
const mixer = new AnimationMixer(vrm.scene);
mixer.clipAction(createVRMAnimationClip(animation, vrm)).play();
mixer.setTime(0);
vrm.update(1 / 60);
const actual = vrm.scene.getObjectByName('springRoot').quaternion.toArray();
const expected = [0, 0, -0.06213744155632879, 0.9980676020975904];
for (let i = 0; i < 4; i++) assert.ok(Math.abs(actual[i] - expected[i]) < 1e-6, `${actual} != ${expected}`);
const moving = (await load(avatarFile, VRMLoaderPlugin)).userData.vrm;
const movingMixer = new AnimationMixer(moving.scene);
movingMixer.clipAction(createVRMAnimationClip(animation, moving)).play();
movingMixer.setTime(0);
moving.update(0);
movingMixer.setTime(1);
moving.update(1 / 60);
const moved = moving.scene.getObjectByName('springRoot').quaternion.toArray();
const expectedMoved = [0, 0, -0.7353478713060093, 0.677689831829961];
for (let i = 0; i < 4; i++) assert.ok(Math.abs(moved[i] - expectedMoved[i]) < 1e-6, `${moved} != ${expectedMoved}`);
console.log('three-vrm-animation: rest and moving retargeted poses with fixed-step springs match');
