// Check exported drawable topology and positions with an independent glTF loader.
import { readFile } from 'node:fs/promises';
import { resolve, join } from 'node:path';
import { pathToFileURL } from 'node:url';

const [file, threeRoot] = process.argv.slice(2);
if (!file || !threeRoot) throw new Error('usage: node drawable_oracle.mjs <file.glb> <three-package>');
const { GLTFLoader } = await import(pathToFileURL(join(resolve(threeRoot), 'examples/jsm/loaders/GLTFLoader.js')));
const bytes = await readFile(file);
const buffer = bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.byteLength);
const result = await new Promise((accept, reject) => new GLTFLoader().parse(buffer, '', accept, reject));
const items = [];
result.scene.traverse(item => { if (item.isPoints || item.isLine) items.push(item); });
const expected = [0,0,0, 1,0,0, 1,1,0, 0,1,0];
if (items.length !== 3 || !items[0].isPoints || !items[1].isLineSegments ||
    !items[2].isLine || items[2].isLineSegments) throw new Error('unexpected drawable topology');
for (const item of items) {
    const actual = Array.from(item.geometry.attributes.position.array);
    if (actual.length !== expected.length || actual.some((value, i) => value !== expected[i]))
        throw new Error('drawable positions changed');
    if (Math.abs(item.material.color.r - 1) > 1e-6 || item.material.color.g !== 0 || item.material.color.b !== 0)
        throw new Error('drawable material color changed');
}
console.log('Three.js loaded points, segments, and line with their authored positions and color');
