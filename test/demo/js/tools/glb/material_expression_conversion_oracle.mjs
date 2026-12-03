// Compare name-based VRM 0 material expressions with converted index bindings.
import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import {resolve,join} from 'node:path';
import {pathToFileURL} from 'node:url';

const [source,converted,modules]=process.argv.slice(2);
if (!modules) throw new Error('usage: node material_expression_conversion_oracle.mjs <source1> <converted0> <node_modules>');
const root=resolve(modules);
const {GLTFLoader}=await import(pathToFileURL(join(root,'three/examples/jsm/loaders/GLTFLoader.js')));
const {VRMLoaderPlugin}=await import(pathToFileURL(join(root,'@pixiv/three-vrm/lib/three-vrm.module.js')));
globalThis.self=globalThis;globalThis.ProgressEvent ??= class ProgressEvent {};
globalThis.createImageBitmap ??= async ()=>({width:2,height:2,close(){}});
async function load(file) {
    const bytes=await readFile(file),loader=new GLTFLoader();loader.register(parser=>new VRMLoaderPlugin(parser));
    const gltf=await loader.parseAsync(bytes.buffer.slice(bytes.byteOffset,bytes.byteOffset+bytes.byteLength),'');
    let material;gltf.scene.traverse(node=>{if(node.isMesh && node.material?.name==='named') material=node.material});
    assert.ok(material?.map && gltf.userData.vrm?.expressionManager);
    return {material,vrm:gltf.userData.vrm};
}
const a=await load(source),b=await load(converted);
for (const weight of [0,0.5,1]) {
    for (const item of [a,b]) {item.vrm.expressionManager.setValue('happy',weight);item.vrm.expressionManager.update();}
    for (const [left,right] of [[a.material.color.toArray(),b.material.color.toArray()],
        [a.material.map.offset.toArray(),b.material.map.offset.toArray()],
        [a.material.map.repeat.toArray(),b.material.map.repeat.toArray()]])
        left.forEach((value,i)=>assert.ok(Math.abs(value-right[i])<1e-6,`material mismatch at ${weight}`));
}
console.log('three-vrm: reverse material color and texture expressions match at three weights');
