// Compare version-converted first/third-person layers in three-vrm.
import assert from 'node:assert/strict';
import { readFile } from 'node:fs/promises';
import { resolve, join } from 'node:path';
import { pathToFileURL } from 'node:url';

const [source0, converted1, source1, converted0, modules] = process.argv.slice(2);
if (!modules) throw new Error('usage: node first_person_conversion_oracle.mjs <source0> <converted1> <source1> <converted0> <node_modules>');
const root=resolve(modules);
const {GLTFLoader}=await import(pathToFileURL(join(root,'three/examples/jsm/loaders/GLTFLoader.js')));
const {VRMLoaderPlugin}=await import(pathToFileURL(join(root,'@pixiv/three-vrm/lib/three-vrm.module.js')));
globalThis.self=globalThis;
globalThis.ProgressEvent ??= class ProgressEvent {};
globalThis.createImageBitmap ??= async () => ({width:2,height:2,close(){}});
async function layers(file) {
    const bytes=await readFile(file), loader=new GLTFLoader();
    loader.register(parser=>new VRMLoaderPlugin(parser));
    const gltf=await loader.parseAsync(bytes.buffer.slice(bytes.byteOffset,bytes.byteOffset+bytes.byteLength),'');
    const first=gltf.userData.vrm.firstPerson;
    assert.ok(first); first.setup();
    const result=[];
    for (const index of [7,10,13]) {
        const node=await gltf.parser.getDependency('node',index);
        const meshes=[]; node.traverse(child=>{if(child.isMesh) meshes.push(child)});
        assert.ok(meshes.length>0);
        result.push(meshes.map(mesh=>[
            mesh.layers.isEnabled(0) || mesh.layers.isEnabled(first.firstPersonOnlyLayer),
            mesh.layers.isEnabled(0) || mesh.layers.isEnabled(first.thirdPersonOnlyLayer)]));
    }
    return result;
}
const a=await layers(source0), b=await layers(converted1), c=await layers(source1), d=await layers(converted0);
assert.deepEqual(a,b); assert.deepEqual(c,d);
for (const sample of [a,b,c,d]) for (let i=0;i<3;i++)
    for (const visibility of sample[i]) assert.deepEqual(visibility,[[true,false],[false,true],[true,true]][i]);
console.log('three-vrm: first-person visibility layers match in both conversion directions');
