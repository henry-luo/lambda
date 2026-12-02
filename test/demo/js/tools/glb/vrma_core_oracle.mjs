// Compare decoded VRMA core keyframes with Three.js GLTFLoader interpolants.
import assert from 'node:assert/strict';
import { readFile } from 'node:fs/promises';
import { resolve, join } from 'node:path';
import { pathToFileURL } from 'node:url';
const [file, modules] = process.argv.slice(2);
if (!file || !modules) throw new Error('usage: node vrma_core_oracle.mjs <file.vrma> <node_modules>');
const root = resolve(modules);
const { GLTFLoader } = await import(pathToFileURL(join(root, 'three/examples/jsm/loaders/GLTFLoader.js')));
globalThis.self = globalThis;
globalThis.ProgressEvent ??= class ProgressEvent { constructor(type, init = {}) { this.type = type; Object.assign(this, init); } };
globalThis.createImageBitmap ??= async () => ({width:2,height:2,close() {}});
const bytes = await readFile(file);
const gltf = await new GLTFLoader().parseAsync(bytes.buffer.slice(bytes.byteOffset,bytes.byteOffset+bytes.byteLength),'');
const tracks = gltf.animations[0].tracks;
for (const [name, seconds, expected] of [
    ['Base.quaternion',0.5,[0,0,0.1986693308,0.9800665778]],
    ['hips.quaternion',0.5,[0,0,0.1986693308,0.9800665778]],
    ['Tip.position',1,[0.6,0.3,0]]]) {
    const track = tracks.find(item => item.name === name); assert.ok(track);
    Array.from(track.createInterpolant().evaluate(seconds)).forEach((value,i) =>
        assert.ok(Math.abs(value-expected[i]) < 1e-6));
}
console.log('Three.js: VRMA fixture core linear quaternion and cubic position samples match');
