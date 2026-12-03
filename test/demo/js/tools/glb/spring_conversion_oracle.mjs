// Compare converted legacy springs at fixed steps after establishing the same forward frame.
import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import {resolve,join} from 'node:path';
import {pathToFileURL} from 'node:url';

const [source,converted,modules]=process.argv.slice(2);
if (!modules) throw new Error('usage: node spring_conversion_oracle.mjs <source> <converted> <node_modules>');
const root=resolve(modules);
const {GLTFLoader}=await import(pathToFileURL(join(root,'three/examples/jsm/loaders/GLTFLoader.js')));
const {VRMLoaderPlugin,VRMUtils}=await import(pathToFileURL(join(root,'@pixiv/three-vrm/lib/three-vrm.module.js')));
globalThis.self=globalThis; globalThis.ProgressEvent ??= class ProgressEvent {};
globalThis.createImageBitmap ??= async()=>({width:2,height:2,close(){}});
async function load(file) {
    const bytes=await readFile(file),loader=new GLTFLoader();
    loader.register(parser=>new VRMLoaderPlugin(parser));
    const gltf=await loader.parseAsync(bytes.buffer.slice(bytes.byteOffset,bytes.byteOffset+bytes.byteLength),'');
    const avatar=gltf.userData.vrm;
    assert.ok(avatar?.springBoneManager);
    VRMUtils.rotateVRM0(avatar); avatar.scene.updateMatrixWorld(true);
    // Legacy loader initializes springs before the caller rotates the avatar.
    avatar.springBoneManager.reset();
    return avatar;
}
const avatars=await Promise.all([load(source),load(converted)]);
for (let step=0;step<30;step++) {
    for (const avatar of avatars) {avatar.update(1/60);avatar.scene.updateMatrixWorld(true);}
    for (const name of ['legacySpringRoot','legacySpringTip']) {
        const bones=avatars.map(avatar=>avatar.scene.getObjectByName(name));
        assert.ok(bones.every(Boolean),`missing ${name}`);
        for (const field of ['quaternion','matrixWorld']) {
            const actual=field==='quaternion'?bones[0][field].toArray():bones[0][field].elements;
            const expected=field==='quaternion'?bones[1][field].toArray():bones[1][field].elements;
            actual.forEach((value,i)=>assert.ok(Math.abs(value-expected[i])<1e-6,
                `step ${step} ${name}.${field}[${i}]: ${value} != ${expected[i]}`));
        }
    }
}
console.log('three-vrm: source and converted spring joint rotations and world matrices match for 30 fixed steps');
