// Independent qualification for the pinned three-vrm twist sample.
import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import {resolve,join} from 'node:path';
import {pathToFileURL} from 'node:url';
const [file, modules, mode] = process.argv.slice(2);
if (!file || !modules) throw new Error('usage: node upstream_vrm_oracle.mjs <avatar.vrm> <node_modules>');
const root=resolve(modules);
const {GLTFLoader}=await import(pathToFileURL(join(root,'three/examples/jsm/loaders/GLTFLoader.js')));
const {VRMLoaderPlugin}=await import(pathToFileURL(join(root,'@pixiv/three-vrm/lib/three-vrm.module.js')));
globalThis.self=globalThis; globalThis.ProgressEvent ??= class ProgressEvent {};
globalThis.createImageBitmap ??= async () => ({width:2,height:2,close(){}});
const bytes=await readFile(file), loader=new GLTFLoader();
loader.register(parser=>new VRMLoaderPlugin(parser));
const gltf=await loader.parseAsync(bytes.buffer.slice(bytes.byteOffset,bytes.byteOffset+bytes.byteLength),'');
const vrm=gltf.userData.vrm;
assert.equal(vrm.meta.name,'VRM1_Constraint_Twist_Sample');
assert.ok(vrm.humanoid.getRawBoneNode('hips'));
assert.ok(vrm.humanoid.getRawBoneNode('head'));
assert.ok(vrm.springBoneManager.joints.size > 0);
assert.ok(vrm.nodeConstraintManager.constraints.size > 0);
let morphs=0; gltf.scene.traverse(node=>{if(node.isMesh) morphs=Math.max(morphs,node.morphTargetInfluences?.length ?? 0)});
assert.equal(morphs,57);
if (mode === '--edited-weights') {
    const node=await gltf.parser.getDependency('node',1); let meshes=0;
    node.traverse(item=>{if(item.isMesh && item.morphTargetInfluences?.length === 57) {
        assert.ok(Math.abs(item.morphTargetInfluences[56]-0.6)<1e-6); meshes++;
    }});
    assert.equal(meshes,7);
    console.log('three-vrm: edited default weight is present on all seven face primitives');
}
console.log(`three-vrm: loaded upstream sample, ${morphs} morphs, ${vrm.springBoneManager.joints.size} spring joints and ${vrm.nodeConstraintManager.constraints.size} constraints`);
