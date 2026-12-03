// Compare VRM-version conversions with three-vrm's 0.x forward convention.
import assert from 'node:assert/strict';
import { readFile } from 'node:fs/promises';
import { resolve, join } from 'node:path';
import { pathToFileURL } from 'node:url';

const [source0, converted1, source1, converted0, modules] = process.argv.slice(2);
if (!modules) throw new Error('usage: node version_conversion_oracle.mjs <source0> <converted1> <source1> <converted0> <node_modules>');
const root = resolve(modules);
const { GLTFLoader } = await import(pathToFileURL(join(root, 'three/examples/jsm/loaders/GLTFLoader.js')));
const { AnimationMixer, Vector3 } = await import(pathToFileURL(join(root, 'three/build/three.module.js')));
const { VRMLoaderPlugin, VRMUtils } = await import(pathToFileURL(join(root, '@pixiv/three-vrm/lib/three-vrm.module.js')));
globalThis.self = globalThis;
globalThis.ProgressEvent ??= class ProgressEvent {};
globalThis.createImageBitmap ??= async () => ({width:2,height:2,close(){}});
async function load(file) {
    const bytes = await readFile(file), loader = new GLTFLoader();
    loader.register(parser => new VRMLoaderPlugin(parser));
    const gltf = await loader.parseAsync(bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.byteLength), '');
    const vrm = gltf.userData.vrm;
    assert.ok(vrm?.humanoid);
    VRMUtils.rotateVRM0(vrm);
    vrm.scene.updateMatrixWorld(true);
    const mixer = new AnimationMixer(gltf.scene);
    if (gltf.animations.length) mixer.clipAction(gltf.animations[0]).play();
    return { vrm, scene:gltf.scene, mixer, animations:gltf.animations };
}
const roles = ['hips','spine','head','leftUpperArm','leftLowerArm','leftHand','rightUpperArm',
    'rightLowerArm','rightHand','leftUpperLeg','leftLowerLeg','leftFoot','rightUpperLeg','rightLowerLeg','rightFoot'];
function close(a,b) { return a.length === b.length && a.every((x,i) => Math.abs(x-b[i]) <= 1e-5 * Math.max(1,Math.abs(x))); }
function meshSamples(scene) {
    const samples = [];
    scene.traverse(node => {
        if (!node.isMesh) return;
        const position = node.geometry.attributes.position;
        if (!position?.count) return;
        for (const index of [0, Math.floor((position.count-1)/2), position.count-1]) {
            const value = new Vector3().fromBufferAttribute(position,index);
            if (node.isSkinnedMesh) node.applyBoneTransform(index,value);
            samples.push(value.applyMatrix4(node.matrixWorld).toArray());
        }
    });
    return samples;
}
async function compare(before, after) {
    const a = await load(before), b = await load(after);
    assert.ok(a.animations.length > 0 && a.animations.length === b.animations.length);
    assert.equal(a.animations[0].duration,b.animations[0].duration);
    for (const time of [0,0.25,0.75]) {
        a.mixer.setTime(time); b.mixer.setTime(time);
        a.scene.updateMatrixWorld(true); b.scene.updateMatrixWorld(true);
        for (const role of roles) {
            const left = a.vrm.humanoid.getRawBoneNode(role), right = b.vrm.humanoid.getRawBoneNode(role);
            assert.ok(left && right, `missing ${role}`);
            assert.ok(close(left.matrixWorld.elements,right.matrixWorld.elements), `world transform changed for ${role} at ${time}`);
        }
        const left = meshSamples(a.scene), right = meshSamples(b.scene);
        assert.ok(left.length > 0 && left.length === right.length);
        left.forEach((sample,i) => assert.ok(close(sample,right[i]), `mesh sample ${i} changed at ${time}`));
    }
}
await compare(source0,converted1);
await compare(source1,converted0);
console.log('three-vrm: both conversions preserve 15 bone world matrices and sampled skinned geometry at three clip times');
