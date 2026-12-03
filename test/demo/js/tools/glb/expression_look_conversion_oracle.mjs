// Compare expression-based gaze and morph weights across VRM versions.
import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import {resolve,join} from 'node:path';
import {pathToFileURL} from 'node:url';

const [source0,converted1,converted0,modules]=process.argv.slice(2);
if (!modules) throw new Error('usage: node expression_look_conversion_oracle.mjs <source0> <converted1> <converted0> <node_modules>');
const root=resolve(modules);
const {GLTFLoader}=await import(pathToFileURL(join(root,'three/examples/jsm/loaders/GLTFLoader.js')));
const {VRMLoaderPlugin,VRMUtils}=await import(pathToFileURL(join(root,'@pixiv/three-vrm/lib/three-vrm.module.js')));
globalThis.self=globalThis; globalThis.ProgressEvent ??= class ProgressEvent {};
globalThis.createImageBitmap ??= async ()=>({width:2,height:2,close(){}});
async function load(file) {
    const bytes=await readFile(file),loader=new GLTFLoader();
    loader.register(parser=>new VRMLoaderPlugin(parser));
    const gltf=await loader.parseAsync(bytes.buffer.slice(bytes.byteOffset,bytes.byteOffset+bytes.byteLength),'');
    const vrm=gltf.userData.vrm; assert.ok(vrm.lookAt?.applier && vrm.expressionManager);
    VRMUtils.rotateVRM0(vrm); vrm.scene.updateMatrixWorld(true); return vrm;
}
const avatars=await Promise.all([source0,converted1,converted0].map(load));
for (const [yaw,pitch] of [[0,0],[30,20],[-45,-20]]) {
    const results=[];
    for (const avatar of avatars) {
        avatar.lookAt.applier.applyYawPitch(yaw,pitch); avatar.expressionManager.update();
        const weights=['lookLeft','lookRight','lookUp','lookDown'].map(name=>avatar.expressionManager.getValue(name));
        const morph=[]; avatar.scene.traverse(node=>{if(node.isMesh && node.morphTargetInfluences?.length) morph.push([...node.morphTargetInfluences])});
        assert.ok(morph.length>0); results.push({weights,morph});
    }
    for (let a=1;a<results.length;a++) {
        results[0].weights.forEach((value,i)=>assert.ok(Math.abs(value-results[a].weights[i])<1e-6));
        assert.equal(results[0].morph.length,results[a].morph.length);
        results[0].morph.forEach((values,i)=>values.forEach((value,j)=>assert.ok(Math.abs(value-results[a].morph[i][j])<1e-6)));
    }
}
console.log('three-vrm: expression gaze and morph weights match after both version conversions');
