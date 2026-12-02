import assert from 'node:assert/strict';import {readFile} from 'node:fs/promises';import {resolve,join} from 'node:path';import {pathToFileURL} from 'node:url';
const [avatarFile, motionFile, modules]=process.argv.slice(2);
if (!avatarFile || !motionFile || !modules) throw new Error('usage: node vrma_retarget_oracle.mjs <avatar.vrm> <motion.vrma> <node_modules>');
const root=resolve(modules);const {GLTFLoader}=await import(pathToFileURL(join(root,'three/examples/jsm/loaders/GLTFLoader.js')));
const {AnimationMixer}=await import(pathToFileURL(join(root,'three/build/three.module.js')));const {VRMLoaderPlugin}=await import(pathToFileURL(join(root,'@pixiv/three-vrm/lib/three-vrm.module.js')));
const {VRMAnimationLoaderPlugin,createVRMAnimationClip}=await import(pathToFileURL(join(root,'@pixiv/three-vrm-animation/lib/three-vrm-animation.module.js')));
globalThis.self=globalThis;globalThis.ProgressEvent??=class ProgressEvent{constructor(t,o){this.type=t;Object.assign(this,o)}};globalThis.createImageBitmap??=async()=>({width:2,height:2,close(){}});
const load=async(path,plugin)=>{const b=await readFile(path);const l=new GLTFLoader();l.register(p=>new plugin(p));return l.parseAsync(b.buffer.slice(b.byteOffset,b.byteOffset+b.byteLength),'')};
const motion=(await load(motionFile,VRMAnimationLoaderPlugin)).userData.vrmAnimations[0];
const result=await load(avatarFile,VRMLoaderPlugin);const vrm=result.userData.vrm;
const clip=createVRMAnimationClip(motion,vrm),mixer=new AnimationMixer(vrm.scene);mixer.clipAction(clip).play();mixer.setTime(1);vrm.humanoid.update();
function near(actual,expected) { actual.forEach((value,i)=>assert.ok(Math.abs(value-expected[i])<1e-6)); }
near(vrm.humanoid.getRawBoneNode('hips').quaternion.toArray(),[0,0,0.3894183338,0.9210609794]);
// The plugin turns the cubic expression into a multi-component track, unlike glTF cubic sampling.
assert.ok(Math.abs(vrm.expressionManager.getValue('happy')+0.6)<1e-6);

const source = await readFile(avatarFile);
const size = source.readUInt32LE(12), json = JSON.parse(source.subarray(20,20+size).toString());
for (const node of json.nodes) if (node.translation) node.translation = node.translation.map(value => value * 2);
json.nodes[2].rotation = [0,0,Math.sin(0.1),Math.cos(0.1)];
const raw = Buffer.from(JSON.stringify(json)), padded = Buffer.concat([raw,Buffer.alloc((4-raw.length%4)%4,0x20)]),tail=source.subarray(20+size);
const header=Buffer.alloc(20);header.write('glTF');header.writeUInt32LE(2,4);header.writeUInt32LE(20+padded.length+tail.length,8);header.writeUInt32LE(padded.length,12);header.write('JSON',16);const data=Buffer.concat([header,padded,tail]);
const loader=new GLTFLoader();loader.register(p=>new VRMLoaderPlugin(p));const altered=(await loader.parseAsync(data.buffer.slice(data.byteOffset,data.byteOffset+data.byteLength),'')).userData.vrm;
const clip2=createVRMAnimationClip(motion,altered),mixer2=new AnimationMixer(altered.scene);mixer2.clipAction(clip2).play();mixer2.setTime(1);altered.humanoid.update();
near(altered.humanoid.getRawBoneNode('hips').quaternion.toArray(),[0,0,Math.sin(0.5),Math.cos(0.5)]);
console.log('three-vrm-animation: hips rotations match on two rest frames; cubic expression sampling differs');
