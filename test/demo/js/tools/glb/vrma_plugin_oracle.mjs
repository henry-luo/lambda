// Check extension-level VRMA mappings using the pinned three-vrm animation plugin.
import assert from 'node:assert/strict';
import { readFile } from 'node:fs/promises';
import { resolve, join } from 'node:path';
import { pathToFileURL } from 'node:url';
const [file, modules] = process.argv.slice(2);
if (!file || !modules) throw new Error('usage: node vrma_plugin_oracle.mjs <file.vrma> <node_modules>');
const root = resolve(modules);
const { GLTFLoader } = await import(pathToFileURL(join(root, 'three/examples/jsm/loaders/GLTFLoader.js')));
const { VRMAnimationLoaderPlugin } = await import(pathToFileURL(join(root, '@pixiv/three-vrm-animation/lib/three-vrm-animation.module.js')));
globalThis.self = globalThis;
globalThis.ProgressEvent ??= class ProgressEvent { constructor(type,init = {}) { this.type = type; Object.assign(this,init); } };
globalThis.createImageBitmap ??= async () => ({width:2,height:2,close() {}});
const bytes = await readFile(file), loader = new GLTFLoader();
loader.register(parser => new VRMAnimationLoaderPlugin(parser));
const gltf = await loader.parseAsync(bytes.buffer.slice(bytes.byteOffset,bytes.byteOffset+bytes.byteLength),'');
assert.equal(gltf.userData.vrmAnimations.length,1);
const animation = gltf.userData.vrmAnimations[0];
assert.ok(animation.humanoidTracks.rotation.has('hips'));
assert.ok(animation.expressionTracks.preset.has('happy'));
assert.ok(animation.lookAtTrack);
const q = animation.humanoidTracks.rotation.get('hips').createInterpolant().evaluate(0.5);
[0,0,0.1986693308,0.9800665778].forEach((value,i) => assert.ok(Math.abs(q[i]-value) < 1e-6));
// This release converts a cubic VEC3 expression track into a three-component number track.
const expression = animation.expressionTracks.preset.get('happy');
assert.equal(expression.getValueSize(),3);
console.log('three-vrm-animation: hips, expression and gaze mappings loaded; cubic expression becomes a three-component track');
