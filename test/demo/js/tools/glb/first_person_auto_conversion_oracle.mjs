// Compare automatic head filtering before and after VRM version conversion.
import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import {resolve,join} from 'node:path';
import {pathToFileURL} from 'node:url';

const [source0,converted1,source1,converted0,modules]=process.argv.slice(2);
if (!modules) throw new Error('usage: node first_person_auto_conversion_oracle.mjs <source0> <converted1> <source1> <converted0> <node_modules>');
const root=resolve(modules);
const {GLTFLoader}=await import(pathToFileURL(join(root,'three/examples/jsm/loaders/GLTFLoader.js')));
const {VRMLoaderPlugin}=await import(pathToFileURL(join(root,'@pixiv/three-vrm/lib/three-vrm.module.js')));
globalThis.self=globalThis; globalThis.ProgressEvent ??= class ProgressEvent {};
globalThis.createImageBitmap ??= async () => ({width:2,height:2,close(){}});
async function masks(file) {
    const bytes=await readFile(file), loader=new GLTFLoader();
    loader.register(parser=>new VRMLoaderPlugin(parser));
    const gltf=await loader.parseAsync(bytes.buffer.slice(bytes.byteOffset,bytes.byteOffset+bytes.byteLength),'');
    const first=gltf.userData.vrm.firstPerson; assert.ok(first); first.setup();
    const node=await gltf.parser.getDependency('node',7), result={first:[],third:[]};
    node.traverse(mesh=>{
        if (!mesh.isMesh) return;
        const indices=Array.from(mesh.geometry.index?.array ?? []);
        if (mesh.layers.isEnabled(0) || mesh.layers.isEnabled(first.firstPersonOnlyLayer)) result.first.push(indices);
        if (mesh.layers.isEnabled(0) || mesh.layers.isEnabled(first.thirdPersonOnlyLayer)) result.third.push(indices);
    });
    result.first.sort((a,b)=>JSON.stringify(a).localeCompare(JSON.stringify(b)));
    result.third.sort((a,b)=>JSON.stringify(a).localeCompare(JSON.stringify(b)));
    return result;
}
const a=await masks(source0), b=await masks(converted1), c=await masks(source1), d=await masks(converted0);
assert.deepEqual(a,b); assert.deepEqual(c,d);
assert.notDeepEqual(a.first,a.third); assert.notDeepEqual(c.first,c.third);
console.log('three-vrm: automatic first-person triangle masks match in both directions');
