import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import {resolve, join} from 'node:path';
import {pathToFileURL} from 'node:url';

const [file, modules, expectedTitle, mode] = process.argv.slice(2);
if (!file || !modules || !expectedTitle) throw new Error('usage: node vrm0_oracle.mjs <avatar.vrm> <node_modules> <title>');
const root = resolve(modules);
const {GLTFLoader} = await import(pathToFileURL(join(root,'three/examples/jsm/loaders/GLTFLoader.js')));
const {VRMLoaderPlugin, VRMUtils} = await import(pathToFileURL(join(root,'@pixiv/three-vrm/lib/three-vrm.module.js')));
globalThis.self = globalThis;
globalThis.ProgressEvent ??= class ProgressEvent { constructor(type, options) { this.type=type; Object.assign(this,options); } };
globalThis.createImageBitmap ??= async () => ({width:2,height:2,close(){}});
const bytes = await readFile(file), loader = new GLTFLoader();
loader.register(parser => new VRMLoaderPlugin(parser));
const result = await loader.parseAsync(bytes.buffer.slice(bytes.byteOffset,bytes.byteOffset+bytes.byteLength),'');
const vrm = result.userData.vrm;
assert.equal(vrm.meta.metaVersion,'0');
assert.equal(vrm.meta.title,expectedTitle);
assert.ok(vrm.humanoid.getRawBoneNode('hips'));
assert.ok(vrm.humanoid.getRawBoneNode('head'));
assert.ok(result.animations.length > 0);
if (mode === 'asymmetric-eyes') {
    const eye = vrm.humanoid.getRawBoneNode('leftEye');
    assert.ok(eye && vrm.lookAt?.applier);
    vrm.lookAt.applier.applyYawPitch(0, 0.4 * 180 / Math.PI);
    assert.equal(vrm.lookAt.applier.rangeMapVerticalUp.outputScale, 20);
    assert.equal(vrm.lookAt.applier.rangeMapVerticalDown.outputScale, 40);
    // The pinned renderer uses the up map for positive pitch; VRMA specifies down.
    assert.ok(Math.abs(eye.quaternion.x + Math.sin((0.4 * 20 / 90) / 2)) < 1e-6);
    console.log('three-vrm: positive legacy pitch uses the up map');
}
if (mode === 'curved-eyes') {
    const length = bytes.readUInt32LE(12);
    const json = JSON.parse(bytes.subarray(20,20+length).toString('utf8').trim());
    assert.deepEqual(json.extensions.VRM.firstPerson.lookAtVerticalDown.curve, [0,0,0,0,1,1,0,0]);
    assert.ok(vrm.humanoid.getRawBoneNode('leftEye'));
    console.log('three-vrm: legacy curve is retained, but this renderer does not evaluate it');
}
if (vrm.expressionManager?.getExpression('happy') && vrm.expressionManager?.getExpression('blink')) {
    let mesh;
    result.scene.traverse(node => { if (node.isMesh && node.morphTargetInfluences?.length >= 2) mesh = node; });
    assert.ok(mesh);
    vrm.expressionManager.setValue('happy',0.5);
    vrm.expressionManager.setValue('blink',1);
    vrm.expressionManager.update();
    assert.ok(Math.abs(mesh.morphTargetInfluences[0]-0.4)<1e-6);
    assert.ok(Math.abs(mesh.morphTargetInfluences[1]-1)<1e-6);
}
if (mode === 'mtoon') {
    const material = await result.parser.getDependency('material',0);
    assert.ok(material.isMToonMaterial);
    assert.ok(Math.abs(material.shadingShiftFactor - (-0.28)) < 1e-6);
    assert.ok(Math.abs(material.shadingToonyFactor - 0.92) < 1e-6);
    for (const [actual,expected] of material.shadeColorFactor.toArray().map((value,i)=>[value,[.2,.4,.8][i] ** 2.2]))
        assert.ok(Math.abs(actual-expected)<1e-6);
    assert.ok(material.shadeMultiplyTexture);
    let projected;
    result.scene.traverse(node => { if (node.material?.name === 'legacy-toon') projected = node.material; });
    assert.ok(projected);
    const expectedShade = [.2,.4,.8].map((value,i) => (value ** 2.2 + [1,0,0][i]) / 2);
    for (let i = 0; i < 3; i++) assert.ok(Math.abs(projected.shadeColorFactor.toArray()[i]-expectedShade[i])<1e-6);
    assert.ok(Math.abs(projected.map.repeat.x-1.25)<1e-6);
    assert.ok(Math.abs(projected.map.repeat.y-0.5)<1e-6);
}
if (mode === 'mtoon-rim') {
    const material = await result.parser.getDependency('material',0);
    assert.ok(material.isMToonMaterial && material.rimMultiplyTexture && material.matcapTexture);
    assert.deepEqual(material.matcapFactor.toArray(),[1,1,1]);
    assert.ok(Math.abs(material.rimLightingMixFactor-0.25)<1e-6);
    assert.ok(Math.abs(material.parametricRimFresnelPowerFactor-3)<1e-6);
    assert.ok(Math.abs(material.parametricRimLiftFactor-0.1)<1e-6);
    const base = [0.5 ** 2.2,0.25 ** 2.2,0];
    for (let i=0;i<3;i++) assert.ok(Math.abs(material.parametricRimColorFactor.toArray()[i]-base[i])<1e-6);
    let projected;
    result.scene.traverse(node => { if (node.material?.name === 'legacy-toon') projected = node.material; });
    assert.ok(projected);
    // The happy expression above has already blended halfway from the gamma-decoded base.
    const expected = [base[0]/2,(base[1]+1)/2,0];
    for (let i=0;i<3;i++) assert.ok(Math.abs(projected.parametricRimColorFactor.toArray()[i]-expected[i])<1e-6);
}
if (mode === 'mtoon-gi') {
    const material = await result.parser.getDependency('material',0);
    assert.ok(material.isMToonMaterial);
    assert.ok(Math.abs(material.giEqualizationFactor-0.75)<1e-6);
    console.log('three-vrm: legacy indirect-light factor maps to GI equalization');
}
if (mode === 'queue' || mode === 'queue-depth') {
    const depthWrite = mode === 'queue-depth';
    const orders = new Set();
    result.scene.traverse(node => {
        if (!node.isMesh) return;
        assert.ok(node.material.transparent);
        assert.equal(node.material.depthWrite,depthWrite);
        orders.add(node.renderOrder);
    });
    assert.deepEqual([...orders].sort((a,b)=>a-b),depthWrite ? [0,1] : [18,19]);
    console.log('three-vrm: legacy transparent queue and depth-write mapping match');
}
if (mode === 'spring') {
    vrm.update(1/60);
    const expected = [
        [0,0,-0.06213744155632879,0.9980676020975904],
        [0,0,0.03736735284673877,0.9993015965869501]
    ];
    for (const [i,name] of ['legacySpringRoot','legacySpringTip'].entries()) {
        const actual=vrm.scene.getObjectByName(name).quaternion.toArray();
        for (let j=0;j<4;j++) assert.ok(Math.abs(actual[j]-expected[i][j])<1e-6,actual);
    }
}
VRMUtils.rotateVRM0(vrm);
if (mode === 'spring-forward') {
    vrm.scene.updateMatrixWorld(true);
    vrm.springBoneManager.setInitState();
    vrm.update(1/60);
    const expected = [[0,0,0.06213744155632879,0.9980676020975904],
        [0,0,-0.03736735284673906,0.99930159658695]];
    for (const [i,name] of ['legacySpringRoot','legacySpringTip'].entries()) {
        const actual = vrm.scene.getObjectByName(name).quaternion.toArray();
        for (let j=0;j<4;j++) assert.ok(Math.abs(actual[j]-expected[i][j])<1e-6,actual);
    }
}
const orientation = vrm.scene.quaternion.toArray();
for (let i = 0; i < 4; i++) assert.ok(Math.abs(orientation[i] - [0,1,0,0][i]) < 1e-6);
console.log(`three-vrm: VRM 0.x ${vrm.meta.title}, humanoid, forward rotation and ${result.animations.length} clip(s) loaded`);
