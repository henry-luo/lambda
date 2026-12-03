// Check retained spring identities and collider groups with the pinned three-vrm loader.
import assert from 'node:assert/strict';
import { readFile } from 'node:fs/promises';
import { resolve, join } from 'node:path';
import { pathToFileURL } from 'node:url';

const [file, modules] = process.argv.slice(2);
if (!file || !modules) throw new Error('usage: node spring_loader_oracle.mjs <avatar.vrm> <node_modules>');
const root = resolve(modules);
const { GLTFLoader } = await import(pathToFileURL(join(root, 'three/examples/jsm/loaders/GLTFLoader.js')));
const { VRMLoaderPlugin } = await import(pathToFileURL(join(root, '@pixiv/three-vrm/lib/three-vrm.module.js')));
globalThis.self = globalThis;
globalThis.createImageBitmap ??= async () => ({width:2, height:2, close() {}});
globalThis.ProgressEvent ??= class ProgressEvent {
    constructor(type, init = {}) { this.type = type; Object.assign(this, init); }
};
const bytes = await readFile(file);
const length = bytes.readUInt32LE(12);
const source = JSON.parse(bytes.subarray(20, 20 + length).toString());
const hips = source.extensions.VRMC_vrm.humanoid.humanBones.hips.node;
const head = source.extensions.VRMC_vrm.humanoid.humanBones.head.node;
source.extensionsUsed.push('VRMC_springBone');
source.extensions.VRMC_springBone = {
    specVersion:'1.0', colliders:[{node:4, shape:{sphere:{radius:0.2}}}],
    colliderGroups:[{colliders:[0]}],
    springs:[{joints:[{node:hips, stiffness:2, dragForce:0.5}, {node:head}], colliderGroups:[0]}]
};
const json = Buffer.from(JSON.stringify(source));
const padded = Buffer.concat([json, Buffer.alloc((4 - json.length % 4) % 4, 0x20)]);
const tail = bytes.subarray(20 + length);
const header = Buffer.alloc(20);
header.write('glTF'); header.writeUInt32LE(2, 4); header.writeUInt32LE(20 + padded.length + tail.length, 8);
header.writeUInt32LE(padded.length, 12); header.write('JSON', 16);
const variant = Buffer.concat([header, padded, tail]);
const loader = new GLTFLoader();
loader.register(parser => new VRMLoaderPlugin(parser));
const result = await loader.parseAsync(variant.buffer.slice(variant.byteOffset, variant.byteOffset + variant.byteLength), '');
const manager = result.userData.vrm.springBoneManager;
assert.ok(manager); assert.equal(manager.joints.size, 1);
const [joint] = manager.joints;
assert.equal(joint.bone, await result.parser.getDependency('node', hips));
assert.equal(joint.child, await result.parser.getDependency('node', head));
assert.equal(joint.settings.stiffness, 2); assert.equal(joint.settings.dragForce, 0.5);
assert.equal(joint.colliderGroups[0].colliders[0].shape.radius, 0.2);
console.log('three-vrm: retained spring node identities, explicit settings and collider group loaded');
