// Compose converted singular transforms independently; glTFLoader decomposes source matrices.
import { readFile } from 'node:fs/promises';
import { resolve, join } from 'node:path';
import { pathToFileURL } from 'node:url';

const [before, after, threeRoot] = process.argv.slice(2);
if (!before || !after || !threeRoot) throw new Error('usage: node singular_matrix_oracle.mjs <before.glb> <after.glb> <three-package>');
const { Matrix4, Vector3, Quaternion } = await import(pathToFileURL(join(resolve(threeRoot), 'build/three.module.js')));
async function json(file) {
    const data = await readFile(file);
    if (data.readUInt32LE(0) !== 0x46546c67 || data.readUInt32LE(16) !== 0x4e4f534a) throw new Error('invalid GLB');
    return JSON.parse(data.subarray(20, 20 + data.readUInt32LE(12)).toString('utf8'));
}
const a = await json(before), b = await json(after);
if (a.nodes.length !== 7 || b.nodes.length !== a.nodes.length) throw new Error('nodes changed');
for (let n = 0; n < a.nodes.length; n++) {
    const node = b.nodes[n];
    const actual = new Matrix4().compose(new Vector3().fromArray(node.translation),
        new Quaternion().fromArray(node.rotation), new Vector3().fromArray(node.scale)).elements;
    if (a.nodes[n].matrix.some((value, i) => Math.abs(value - actual[i]) > 1e-6 * Math.max(1, Math.abs(value))))
        throw new Error(`matrix changed at node ${n}`);
}
console.log('Three.js composition preserves seven singular transforms');
