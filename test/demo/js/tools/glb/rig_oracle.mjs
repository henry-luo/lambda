// compare a source glTF and an exported GLB using an independently supplied Three.js package.
import { readFile } from 'node:fs/promises';
import { resolve, join } from 'node:path';
import { pathToFileURL } from 'node:url';
import assert from 'node:assert/strict';

const [sourcePath, outputPath, threeRoot, sampleTimes] = process.argv.slice(2);
if (!sourcePath || !outputPath || !threeRoot) {
    throw new Error('usage: node rig_oracle.mjs <source.gltf|glb|vrm> <export.glb|vrm> <three-package-dir>');
}
const root = resolve(threeRoot);
const { GLTFLoader } = await import(pathToFileURL(join(root, 'examples/jsm/loaders/GLTFLoader.js')));
const { AnimationMixer, Vector3 } = await import(pathToFileURL(join(root, 'build/three.module.js')));
// Texture decoding is outside this vertex-position oracle; retain the loader's image path.
globalThis.self = globalThis;
globalThis.ProgressEvent ??= class ProgressEvent {
    constructor(type, init = {}) { this.type = type; Object.assign(this, init); }
};
globalThis.createImageBitmap ??= async () => ({ width: 2, height: 2, close() {} });
const sourceBytes = await readFile(sourcePath);
const source = sourceBytes.subarray(0, 4).toString() === 'glTF'
    ? sourceBytes.buffer.slice(sourceBytes.byteOffset, sourceBytes.byteOffset + sourceBytes.byteLength)
    : sourceBytes.toString('utf8');
const bytes = await readFile(outputPath);
const binary = bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.byteLength);
const [original, exported] = await Promise.all([
    new GLTFLoader().parseAsync(source, ''), new GLTFLoader().parseAsync(binary, '')
]);
function skinnedMesh(scene) {
    let result;
    scene.traverse(node => { if (node.isSkinnedMesh) result = node; });
    return result;
}
const a = skinnedMesh(original.scene), b = skinnedMesh(exported.scene);
assert.ok(a && b, 'both scenes must contain a skinned mesh');
assert.equal(a.geometry.attributes.position.count, b.geometry.attributes.position.count);
assert.ok(original.animations.length && exported.animations.length, 'both scenes need an animation');
const sourceMixer = new AnimationMixer(original.scene), outputMixer = new AnimationMixer(exported.scene);
sourceMixer.clipAction(original.animations[0]).play();
outputMixer.clipAction(exported.animations[0]).play();
const times = sampleTimes ? sampleTimes.split(',').map(Number) : [0, 0.25, 0.5, 0.75, 1];
assert.ok(times.length && times.every(Number.isFinite), 'sample times must be finite');
for (const time of times) {
    sourceMixer.setTime(time); outputMixer.setTime(time);
    original.scene.updateMatrixWorld(true); exported.scene.updateMatrixWorld(true);
    for (let i = 0; i < a.geometry.attributes.position.count; i++) {
        const before = a.localToWorld(a.getVertexPosition(i, new Vector3()));
        const after = b.localToWorld(b.getVertexPosition(i, new Vector3()));
        assert.ok(before.distanceTo(after) < 1e-5,
            `time ${time}, vertex ${i}: ${before.toArray()} vs ${after.toArray()}`);
    }
}
console.log(`Three.js: ${a.geometry.attributes.position.count} skinned vertices match at ${times.length} clip times`);
