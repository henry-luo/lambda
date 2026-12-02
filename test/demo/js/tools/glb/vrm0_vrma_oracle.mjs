import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import {resolve,join} from 'node:path';
import {pathToFileURL} from 'node:url';

const [avatarFile,motionFile,modules,mode] = process.argv.slice(2);
if (!avatarFile || !motionFile || !modules) throw new Error('usage: node vrm0_vrma_oracle.mjs <avatar.vrm> <motion.vrma> <node_modules>');
const root=resolve(modules);
const {GLTFLoader}=await import(pathToFileURL(join(root,'three/examples/jsm/loaders/GLTFLoader.js')));
const {AnimationMixer}=await import(pathToFileURL(join(root,'three/build/three.module.js')));
const {VRMLoaderPlugin}=await import(pathToFileURL(join(root,'@pixiv/three-vrm/lib/three-vrm.module.js')));
const {VRMAnimationLoaderPlugin,createVRMAnimationClip}=await import(pathToFileURL(join(root,'@pixiv/three-vrm-animation/lib/three-vrm-animation.module.js')));
globalThis.self=globalThis;
globalThis.ProgressEvent ??= class ProgressEvent { constructor(type,options) { this.type=type; Object.assign(this,options); } };
globalThis.createImageBitmap ??= async () => ({width:2,height:2,close(){}});
async function load(path,plugin) {
    const bytes=await readFile(path),loader=new GLTFLoader();
    loader.register(parser=>new plugin(parser));
    return loader.parseAsync(bytes.buffer.slice(bytes.byteOffset,bytes.byteOffset+bytes.byteLength),'');
}
const motion=(await load(motionFile,VRMAnimationLoaderPlugin)).userData.vrmAnimations[0];
const vrm=(await load(avatarFile,VRMLoaderPlugin)).userData.vrm;
const mixer=new AnimationMixer(vrm.scene);
mixer.clipAction(createVRMAnimationClip(motion,vrm)).play();
mixer.setTime(1); vrm.update(0);
const rotation=vrm.humanoid.getRawBoneNode('hips').quaternion.toArray();
for (let i=0;i<4;i++) assert.ok(Math.abs(rotation[i]-[0,0,-0.3894183338,0.9210609794][i])<1e-6,rotation);
if (mode === 'gaze') {
    assert.ok(Math.abs(vrm.expressionManager.getValue('lookLeft')-0.2546479)<1e-6);
    let mesh;
    vrm.scene.traverse(node => { if (node.isMesh && node.morphTargetInfluences?.length >= 2) mesh=node; });
    assert.ok(mesh && Math.abs(mesh.morphTargetInfluences[1]-0.2546479)<1e-6);
}
if (mode === 'eyes') {
    for (const name of ['leftEye','rightEye']) {
        const eye=vrm.humanoid.getRawBoneNode(name).quaternion.toArray();
        for (let i=0;i<4;i++) assert.ok(Math.abs(eye[i]-[0,0.022220392680564527,0,0.9997530965939149][i])<1e-6,eye);
    }
}
console.log('three-vrm-animation: VRM 0.x retargeted hips quaternion matches');
