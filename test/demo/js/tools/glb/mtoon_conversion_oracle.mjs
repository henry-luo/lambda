// Compare legacy MToon parameters and expression bindings after conversion.
import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import {resolve,join} from 'node:path';
import {pathToFileURL} from 'node:url';

const [source,converted,modules]=process.argv.slice(2);
if (!modules) throw new Error('usage: node mtoon_conversion_oracle.mjs <source> <converted> <node_modules>');
const root=resolve(modules);
const {GLTFLoader}=await import(pathToFileURL(join(root,'three/examples/jsm/loaders/GLTFLoader.js')));
const {VRMLoaderPlugin}=await import(pathToFileURL(join(root,'@pixiv/three-vrm/lib/three-vrm.module.js')));
globalThis.self=globalThis; globalThis.ProgressEvent ??= class ProgressEvent {};
globalThis.createImageBitmap ??= async ()=>({width:2,height:2,close(){}});
async function load(file) {
    const bytes=await readFile(file),loader=new GLTFLoader();
    loader.register(parser=>new VRMLoaderPlugin(parser));
    const gltf=await loader.parseAsync(bytes.buffer.slice(bytes.byteOffset,bytes.byteOffset+bytes.byteLength),'');
    const vrm=gltf.userData.vrm, material=await gltf.parser.getDependency('material',0);
    assert.ok(vrm?.expressionManager && material.isMToonMaterial);
    return {vrm,material};
}
const a=await load(source),b=await load(converted);
const scalars=['opacity','shadingShiftFactor','shadingToonyFactor','giEqualizationFactor','rimLightingMixFactor',
    'parametricRimFresnelPowerFactor','parametricRimLiftFactor','outlineWidthFactor','outlineLightingMixFactor',
    'uvAnimationScrollXSpeedFactor','uvAnimationScrollYSpeedFactor','uvAnimationRotationSpeedFactor'];
const colors=['color','shadeColorFactor','parametricRimColorFactor','outlineColorFactor'];
function close(x,y,label) {assert.ok(Number.isFinite(x) && Number.isFinite(y) && Math.abs(x-y)<1e-6,`${label}: ${x} != ${y}`)}
for (const weight of [0,0.5,1]) {
    for (const item of [a,b]) {item.vrm.expressionManager.setValue('happy',weight);item.vrm.expressionManager.update();}
    for (const key of scalars) close(a.material[key],b.material[key],key);
    for (const key of colors) a.material[key].toArray().forEach((value,i)=>close(value,b.material[key].toArray()[i],`${key}[${i}]`));
    for (const key of ['map','shadeMultiplyTexture','rimMultiplyTexture','matcapTexture',
        'outlineWidthMultiplyTexture','uvAnimationMaskTexture','normalMap','emissiveMap']) {
        assert.equal(!!a.material[key],!!b.material[key],`${key} presence differs`);
        if (!a.material[key]) continue;
        for (const part of ['offset','repeat']) a.material[key][part].toArray().forEach((value,i)=>
            close(value,b.material[key][part].toArray()[i],`${key}.${part}[${i}]`));
    }
}
console.log('three-vrm: MToon factors and color/texture expressions match at three weights');
