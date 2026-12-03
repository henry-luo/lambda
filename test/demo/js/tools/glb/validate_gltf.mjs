// validate an exported GLB with an independently installed Khronos validator.
import { readFile } from 'node:fs/promises';
import { resolve, join } from 'node:path';
import { pathToFileURL, fileURLToPath } from 'node:url';

const [file, packageRoot] = process.argv.slice(2);
if (!file || !packageRoot) throw new Error('usage: node validate_gltf.mjs <file.glb> <gltf-validator-package>');
const validator = await import(pathToFileURL(join(resolve(packageRoot), 'index.js')));
const data = await readFile(file);
const result = await validator.default.validateBytes(new Uint8Array(data), {
    uri: file, maxIssues: 0, writeTimestamp: false,
    externalResourceFunction: async uri => new Uint8Array(await readFile(fileURLToPath(new URL(uri, pathToFileURL(resolve(file))))))
});
console.log(JSON.stringify(result.issues, null, 2));
if (result.issues.numErrors) process.exitCode = 1;
