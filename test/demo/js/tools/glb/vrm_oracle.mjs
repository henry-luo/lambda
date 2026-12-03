// check a VRM fixture with independently installed three-vrm and Three.js.
import { readFile } from 'node:fs/promises';
import { resolve, join } from 'node:path';
import { pathToFileURL } from 'node:url';
import assert from 'node:assert/strict';

const [file, modules, expectedName, expectedHeadIndex, autoMask] = process.argv.slice(2);
if (!file || !modules || !expectedName) {
    throw new Error('usage: node vrm_oracle.mjs <file.vrm> <node_modules> <expected-name>');
}
const root = resolve(modules);
const { GLTFLoader } = await import(pathToFileURL(join(root, 'three/examples/jsm/loaders/GLTFLoader.js')));
const { VRMLoaderPlugin, VRMLookAtExpressionApplier, VRMLookAtRangeMap } = await import(pathToFileURL(join(root, '@pixiv/three-vrm/lib/three-vrm.module.js')));
globalThis.self = globalThis;
globalThis.ProgressEvent ??= class ProgressEvent {
    constructor(type, init = {}) { this.type = type; Object.assign(this, init); }
};
// texture pixels do not affect this metadata, rig and animation oracle.
globalThis.createImageBitmap ??= async () => ({ width: 2, height: 2, close() {} });
const bytes = await readFile(file);
const loader = new GLTFLoader();
loader.register(parser => new VRMLoaderPlugin(parser));
const result = await loader.parseAsync(bytes.buffer.slice(bytes.byteOffset, bytes.byteOffset + bytes.byteLength), '');
const vrm = result.userData.vrm;
assert.ok(vrm, 'VRM plugin must recognize the model');
assert.equal(vrm.meta.name, expectedName);
assert.equal(vrm.humanoid.getRawBoneNode('hips')?.name, 'hips');
assert.equal(vrm.humanoid.getRawBoneNode('head')?.name, autoMask === '--role-viewer' ? 'alternate_head' : 'head');
if (expectedHeadIndex != null) {
    assert.ok(vrm.humanoid.getRawBoneNode('head') === await result.parser.getDependency('node', Number(expectedHeadIndex)),
        'head must reference the expected glTF node');
}
let skinned = false;
result.scene.traverse(node => { skinned ||= !!node.isSkinnedMesh; });
assert.ok(skinned, 'fixture must contain a skinned mesh');
assert.ok(result.animations.length, 'fixture must contain an animation');
console.log(`three-vrm: ${vrm.meta.name}, humanoid roles, skinned mesh and ${result.animations.length} clip(s) loaded`);
if (autoMask === '--matcap-expression') {
    let material;
    result.scene.traverse(node => { if (node.material?.isMToonMaterial) material = node.material; });
    assert.ok(material?.matcapTexture, 'MatCap texture must load');
    vrm.expressionManager.setValue('happy',0.5);
    vrm.expressionManager.update();
    for (const [actual, expected] of material.matcapFactor.toArray().map((value,i)=>[value,[1,0.5,0.5][i]]))
        assert.ok(Math.abs(actual-expected)<1e-6);
    console.log('three-vrm: edited MatCap texture and expression loaded');
}
if (autoMask === '--transparent-queue') {
    let mesh;
    result.scene.traverse(node => { if (node.isMesh && node.material?.isMToonMaterial) mesh = node; });
    assert.ok(mesh && mesh.material.transparent && mesh.material.depthWrite);
    assert.equal(mesh.renderOrder,3);
    assert.ok(Math.abs(mesh.material.opacity-0.5)<1e-6);
    console.log('three-vrm: transparent depth write and render queue loaded');
}
if (autoMask === '--outline') {
    let mesh;
    result.scene.traverse(node => { if (node.isMesh && Array.isArray(node.material) &&
        node.material.some(material => material.isMToonMaterial)) mesh = node; });
    const surface = mesh?.material.find(material => material.isMToonMaterial && !material.isOutline);
    const outline = mesh?.material.find(material => material.isMToonMaterial && material.isOutline);
    assert.ok(surface && outline, 'MToon outline must create a back-face pass');
    assert.equal(surface.outlineWidthMode,'worldCoordinates');
    assert.ok(Math.abs(surface.outlineWidthFactor-0.125)<1e-6);
    assert.deepEqual(surface.outlineColorFactor.toArray(),[1,0,0]);
    assert.ok(Math.abs(surface.outlineLightingMixFactor-0.25)<1e-6);
    console.log('three-vrm: edited MToon outline fields and pass loaded');
}
if (autoMask === '--shade-texture') {
    let material;
    result.scene.traverse(node => { if (node.material?.isMToonMaterial) material = node.material; });
    assert.ok(material?.shadeMultiplyTexture, 'shade texture must load');
    assert.ok(Math.abs(material.shadeMultiplyTexture.offset.x-0.25)<1e-6);
    const jsonLength = bytes.readUInt32LE(12);
    const json = JSON.parse(bytes.subarray(20,20+jsonLength).toString('utf8').trim());
    assert.equal(json.materials[0].extensions.VRMC_materials_mtoon.shadeMultiplyTexture.index,1);
    console.log('three-vrm: retargeted shade texture and transform loaded');
}
if (autoMask === '--texture-add-remove') {
    let material;
    result.scene.traverse(node => { if (node.material?.isMToonMaterial) material = node.material; });
    assert.ok(material?.rimMultiplyTexture, 'added rim texture must load');
    assert.equal(material.shadeMultiplyTexture, null, 'removed shade texture must stay absent');
    console.log('three-vrm: added rim and removed shade texture loaded');
}
if (autoMask === '--matrix-edit') {
    const node = await result.parser.getDependency('node', 8);
    node.updateMatrix();
    const expected = [-2,0,0,0,0,1,0,0,0,0,3,0,1,2,3,1];
    for (const [actual, value] of node.matrix.elements.map((entry, i) => [entry, expected[i]]))
        assert.ok(Math.abs(actual - value) < 1e-6, 'matrix-authored node must retain its edited transform');
    console.log('Three.js: edited signed-scale node matrix matches');
}
if (autoMask === '--gi' || autoMask === '--gi-viewer') {
    let material;
    result.scene.traverse(node => { if (node.material?.isMToonMaterial) material = node.material; });
    assert.ok(material?.isMToonMaterial);
    assert.ok(Math.abs(material.giEqualizationFactor-(autoMask === '--gi' ? 0.75 : 0.25))<1e-6);
    console.log('three-vrm: edited MToon GI equalization factor loaded');
}
if (autoMask === '--edited-first-person') {
    assert.deepEqual(vrm.firstPerson.meshAnnotations.slice(0, 2).map(annotation => annotation.type),
        ['thirdPersonOnly', 'both']);
    console.log('three-vrm: edited first-person annotations loaded');
}
if (autoMask === '--viewer-first-person') {
    assert.equal(vrm.firstPerson.meshAnnotations[0].type, 'thirdPersonOnly');
    console.log('three-vrm: viewer-edited first-person annotation loaded');
}
if (autoMask === '--edited-look-at') {
    assert.deepEqual(vrm.lookAt.offsetFromHeadBone.toArray(), [0, 0.1, 0]);
    assert.equal(vrm.lookAt.applier.rangeMapHorizontalOuter.inputMaxValue, 60);
    assert.equal(vrm.lookAt.applier.rangeMapHorizontalOuter.outputScale, 0.6);
    console.log('three-vrm: edited look-at settings loaded');
}
if (autoMask === '--edited-expression') {
    const happy = vrm.expressionManager.getExpression('happy');
    assert.equal(happy.isBinary, true);
    assert.equal(happy.overrideBlink, 'block');
    console.log('three-vrm: edited expression settings loaded');
}
if (autoMask === '--edited-morph-weight') {
    assert.ok(Math.abs(vrm.expressionManager.getExpression('happy').binds[0].weight - 0.3) < 1e-6);
    console.log('three-vrm: edited morph binding weight loaded');
}
if (autoMask === '--edited-spring') {
    const joint = [...vrm.springBoneManager.joints][0];
    assert.equal(joint.settings.stiffness, 3);
    assert.equal(joint.settings.gravityPower, 4);
    assert.deepEqual(joint.settings.gravityDir.toArray(), [1, 0, 0]);
    console.log('three-vrm: edited spring joint settings loaded');
}
if (autoMask === '--edited-constraint') {
    const constraint = [...vrm.nodeConstraintManager.constraints][0];
    assert.ok(Math.abs(constraint.weight - 0.4) < 1e-6);
    assert.equal(constraint.source.name, 'hips');
    assert.equal(constraint.destination.name, 'spine');
    console.log('three-vrm: edited node constraint loaded');
}
if (autoMask === '--auto-mask' || autoMask === '--all-head') {
    vrm.firstPerson.setup();
    let masked;
    result.scene.traverse(node => { if (node.isSkinnedMesh && node.name.endsWith('(erase)')) masked = node; });
    assert.ok(masked, 'three-vrm must create a head-masked skin');
    assert.deepEqual(Array.from(masked.geometry.index.array), autoMask === '--all-head' ? [] : [0, 1, 2, 0, 2, 3]);
    console.log('three-vrm: automatic first-person triangle mask matches');
}
// Compare the binary blink suppression and blend override against Lambda's package tests.
if (autoMask !== '--edited-expression' && autoMask !== '--edited-morph-weight' && vrm.expressionManager?.getExpression('happy') && vrm.expressionManager?.getExpression('blink')) {
    let mesh;
    result.scene.traverse(node => { if (node.isMesh && !node.name.endsWith('(erase)') && node.morphTargetInfluences?.length >= 2) mesh = node; });
    assert.ok(mesh, 'fixture must expose morph targets');
    for (const [happy, blink, expected] of [[0.5, 1, [0.4, 0]], [0, 1, [0, 1]], [1, 1, [0.8, 0]]]) {
        vrm.expressionManager.setValue('happy', happy);
        vrm.expressionManager.setValue('blink', blink);
        vrm.expressionManager.update();
        expected.forEach((value, i) => assert.ok(Math.abs(mesh.morphTargetInfluences[i] - value) < 1e-6));
    }
    console.log('three-vrm: expression morph weights and blink override match');
}
// Reopen an in-memory variant to compare explicit first/third-person layer semantics.
const jsonLength = bytes.readUInt32LE(12);
const source = JSON.parse(bytes.subarray(20, 20 + jsonLength).toString());
const meshNodes = source.nodes.flatMap((node, index) => node.mesh == null ? [] : [index]);
if (meshNodes.length >= 3) {
    const flags = ['firstPersonOnly', 'thirdPersonOnly', 'both'];
    source.extensions.VRMC_vrm.firstPerson = {meshAnnotations: meshNodes.map((node, index) => ({node, type: flags[index % 3]}))};
    const json = Buffer.from(JSON.stringify(source));
    const padded = Buffer.concat([json, Buffer.alloc((4 - json.length % 4) % 4, 0x20)]);
    const tail = bytes.subarray(20 + jsonLength);
    const header = Buffer.alloc(20);
    header.write('glTF'); header.writeUInt32LE(2, 4); header.writeUInt32LE(20 + padded.length + tail.length, 8);
    header.writeUInt32LE(padded.length, 12); header.write('JSON', 16);
    const variant = Buffer.concat([header, padded, tail]);
    const loaded = await loader.parseAsync(variant.buffer.slice(variant.byteOffset, variant.byteOffset + variant.byteLength), '');
    const firstPerson = loaded.userData.vrm.firstPerson;
    firstPerson.setup();
    for (const [index, node] of meshNodes.entries()) {
        const root = await loaded.parser.getDependency('node', node);
        let mesh;
        root.traverse(child => { if (child.isMesh) mesh = child; });
        assert.ok(mesh, `node ${node} must have a mesh`);
        const first = mesh.layers.isEnabled(0) || mesh.layers.isEnabled(firstPerson.firstPersonOnlyLayer);
        const third = mesh.layers.isEnabled(0) || mesh.layers.isEnabled(firstPerson.thirdPersonOnlyLayer);
        assert.deepEqual([first, third], [[true, false], [false, true], [true, true]][index % 3]);
    }
    console.log('three-vrm: explicit first-person visibility modes match');
}

// The package's angle mapping uses the same VRM look-at-space convention.
const gazeValues = {};
const gazeManager = {setValue(name, weight) { gazeValues[name] = weight; }};
const gazeMaps = [[90, 1], [60, 0.8], [45, 0.9], [30, 0.6]].map(([input, output]) => new VRMLookAtRangeMap(input, output));
const gaze = new VRMLookAtExpressionApplier(gazeManager, ...gazeMaps);
for (const [yaw, pitch, expected] of [[30, -15, [0.4, 0, 0.3, 0]], [-90, 45, [0, 0.8, 0, 0.9]]]) {
    gaze.applyYawPitch(yaw, pitch);
    ['lookLeft', 'lookRight', 'lookUp', 'lookDown'].forEach((name, i) =>
        assert.ok(Math.abs(gazeValues[name] - expected[i]) < 1e-9));
}
console.log('three-vrm: expression look-at angle mapping matches');
// Check the caller-supplied live look-at-space transform independently with Three.js.
const { Matrix4, Quaternion, Vector3 } = await import(pathToFileURL(join(root, 'three/build/three.module.js')));
const gazeSpace = new Matrix4().compose(new Vector3(3, 2, 1), new Quaternion(0, Math.SQRT1_2, 0, Math.SQRT1_2), new Vector3(1, 1, 1));
const worldTarget = new Vector3(1, -1, 1).applyMatrix4(gazeSpace);
const localTarget = worldTarget.applyMatrix4(gazeSpace.clone().invert());
const yaw = Math.atan2(localTarget.x, localTarget.z) * 180 / Math.PI;
const pitch = Math.atan2(-localTarget.y, Math.hypot(localTarget.x, localTarget.z)) * 180 / Math.PI;
assert.ok(Math.abs(yaw - 45) < 1e-6 && Math.abs(pitch - 35.264389682754654) < 1e-6);
console.log('Three.js: world-space look-at target angles match');
// When the fixture supplies a color bind, check the actual loaded shared material too.
const materialBind = source.extensions.VRMC_vrm.expressions?.preset?.happy?.materialColorBinds?.[0];
if (materialBind?.type === 'color') {
    const materials = new Map();
    result.scene.traverse(object => {
        for (const material of Array.isArray(object.material) ? object.material : [object.material]) {
            if (material && result.parser.associations.get(material)?.materials === materialBind.material)
                materials.set(material, (materials.get(material) ?? 0) + 1);
        }
    });
    assert.ok(materials.size);
    const base = source.materials[materialBind.material].pbrMetallicRoughness?.baseColorFactor ?? [1,1,1,1];
    vrm.expressionManager.setValue('happy', 0.5);
    vrm.expressionManager.setValue('blink', 0);
    vrm.expressionManager.update();
    for (const [material, uses] of materials) {
        // three-vrm 3.5.5 creates a bind per mesh use, even for a shared material object.
        const expected = base.map((value, i) => value + (materialBind.targetValue[i] - value) * 0.5 * uses);
        [...material.color.toArray(), material.opacity].forEach((value, i) =>
            assert.ok(Math.abs(value - expected[i]) < 1e-6));
    }
    console.log(`three-vrm 3.5.5: material bindings follow ${[...materials.values()].join(',')} mesh use(s) per object`);
}
