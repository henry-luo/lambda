// Compare legacy and current linear look-at mapping with three-vrm.
import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import {resolve,join} from 'node:path';
import {pathToFileURL} from 'node:url';

const [source0,converted1,converted0,modules]=process.argv.slice(2);
if (!modules) throw new Error('usage: node look_conversion_oracle.mjs <source0> <converted1> <converted0> <node_modules>');
const root=resolve(modules);
const {GLTFLoader}=await import(pathToFileURL(join(root,'three/examples/jsm/loaders/GLTFLoader.js')));
const {Quaternion}=await import(pathToFileURL(join(root,'three/build/three.module.js')));
const {VRMLoaderPlugin,VRMUtils}=await import(pathToFileURL(join(root,'@pixiv/three-vrm/lib/three-vrm.module.js')));
globalThis.self=globalThis; globalThis.ProgressEvent ??= class ProgressEvent {};
globalThis.createImageBitmap ??= async ()=>({width:2,height:2,close(){}});
async function load(file) {
    const bytes=await readFile(file),loader=new GLTFLoader();
    loader.register(parser=>new VRMLoaderPlugin(parser));
    const gltf=await loader.parseAsync(bytes.buffer.slice(bytes.byteOffset,bytes.byteOffset+bytes.byteLength),'');
    const vrm=gltf.userData.vrm; assert.ok(vrm.lookAt?.applier);
    VRMUtils.rotateVRM0(vrm); vrm.scene.updateMatrixWorld(true); return vrm;
}
const avatars=await Promise.all([source0,converted1,converted0].map(load));
for (const avatar of avatars) {
    const offset=avatar.lookAt.offsetFromHeadBone.toArray();
    [0.1,0.2,-0.3].forEach((value,i)=>assert.ok(Math.abs(value-offset[i])<1e-6));
}
for (const [yaw,pitch] of [[0,0],[30,20],[-45,-20]]) {
    const rotations=[];
    for (const avatar of avatars) {
        avatar.humanoid.resetRawPose(); avatar.scene.updateMatrixWorld(true);
        avatar.lookAt.applier.applyYawPitch(yaw,pitch); avatar.scene.updateMatrixWorld(true);
        rotations.push(['leftEye','rightEye'].map(role=>{
            const node=avatar.humanoid.getRawBoneNode(role); assert.ok(node);
            return node.getWorldQuaternion(new Quaternion()).toArray();
        }));
    }
    for (let avatar=1;avatar<rotations.length;avatar++) for (let eye=0;eye<2;eye++) {
        const a=rotations[0][eye], b=rotations[avatar][eye];
        const dot=Math.abs(a.reduce((sum,value,i)=>sum+value*b[i],0));
        assert.ok(Math.abs(1-dot)<1e-6,`gaze differs at ${yaw},${pitch}`);
    }
}
console.log('three-vrm: linear bone gaze and offset match after both version conversions');
