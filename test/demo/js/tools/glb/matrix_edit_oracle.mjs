// Compare retained node transforms before and after editing with Three.js.
import { readFile } from 'node:fs/promises';
import { resolve, join } from 'node:path';
import { pathToFileURL } from 'node:url';

const [before, after, threeRoot] = process.argv.slice(2);
if (!before || !after || !threeRoot) throw new Error('usage: node matrix_edit_oracle.mjs <before.glb> <after.glb> <three-package>');
const { GLTFLoader } = await import(pathToFileURL(join(resolve(threeRoot), 'examples/jsm/loaders/GLTFLoader.js')));
async function load(file) {
    const data = await readFile(file);
    const buffer = data.buffer.slice(data.byteOffset, data.byteOffset + data.byteLength);
    const gltf = await new Promise((accept, reject) => new GLTFLoader().parse(buffer, '', accept, reject));
    gltf.scene.updateMatrixWorld(true);
    const node = gltf.scene.getObjectByName('matrix');
    if (!node) throw new Error('node missing');
    return node.matrixWorld.elements;
}
const a = await load(before), b = await load(after);
if (a.some((value, i) => Math.abs(value - b[i]) > 1e-6 * Math.max(1, Math.abs(value))))
    throw new Error('node world transform changed');
console.log('Three.js world transform preserved after matrix-to-TRS conversion');
