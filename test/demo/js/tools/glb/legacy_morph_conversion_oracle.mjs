// Compare VRM 0 morph expressions with their converted VRM 1.0 bindings.
import assert from 'node:assert/strict';
import { readFile } from 'node:fs/promises';
import { resolve, join } from 'node:path';
import { pathToFileURL } from 'node:url';

const [source, converted, modules] = process.argv.slice(2);
if (!modules) throw new Error('usage: node legacy_morph_conversion_oracle.mjs <source0.vrm> <converted1.vrm> <node_modules>');
const root = resolve(modules);
const { GLTFLoader } = await import(pathToFileURL(join(root,'three/examples/jsm/loaders/GLTFLoader.js')));
const { Vector3 } = await import(pathToFileURL(join(root,'three/build/three.module.js')));
const { VRMLoaderPlugin, VRMUtils } = await import(pathToFileURL(join(root,'@pixiv/three-vrm/lib/three-vrm.module.js')));
globalThis.self = globalThis;
globalThis.ProgressEvent ??= class ProgressEvent {};
globalThis.createImageBitmap ??= async () => ({width:2,height:2,close(){}});
async function load(file) {
    const bytes=await readFile(file), loader=new GLTFLoader();
    loader.register(parser=>new VRMLoaderPlugin(parser));
    const gltf=await loader.parseAsync(bytes.buffer.slice(bytes.byteOffset,bytes.byteOffset+bytes.byteLength),'');
    const vrm=gltf.userData.vrm;
    assert.ok(vrm?.expressionManager);
    VRMUtils.rotateVRM0(vrm);
    vrm.scene.updateMatrixWorld(true);
    return vrm;
}
function samples(vrm, happy, blink) {
    vrm.expressionManager.setValue('happy',happy);
    vrm.expressionManager.setValue('blink',blink);
    vrm.expressionManager.update();
    vrm.scene.updateMatrixWorld(true);
    const result=[];
    vrm.scene.traverse(mesh=>{
        if (!mesh.isMesh || !mesh.morphTargetInfluences?.length) return;
        const position=mesh.geometry.attributes.position;
        const sample=new Vector3();
        mesh.getVertexPosition(Math.floor((position.count-1)/2),sample);
        result.push({weights:[...mesh.morphTargetInfluences],point:sample.applyMatrix4(mesh.matrixWorld).toArray()});
    });
    return result;
}
const a=await load(source), b=await load(converted);
for (const [happy,blink] of [[0,0],[0.5,0],[0.5,1]]) {
    const left=samples(a,happy,blink), right=samples(b,happy,blink);
    assert.ok(left.length>0 && left.length===right.length);
    for (let i=0;i<left.length;i++) for (const field of ['weights','point']) {
        assert.equal(left[i][field].length,right[i][field].length);
        left[i][field].forEach((v,j)=>assert.ok(Math.abs(v-right[i][field][j])<1e-6,`${field} changed at ${happy}, ${blink}`));
    }
}
console.log('three-vrm: legacy and converted preset morph expressions match at three weights');
