// Independent fixed-pose comparison for the VRM 1.0 node-constraint rotations.
import assert from 'node:assert/strict';
import { resolve, join } from 'node:path';
import { pathToFileURL } from 'node:url';
const [modules] = process.argv.slice(2);
if (!modules) throw new Error('usage: node constraint_oracle.mjs <node_modules>');
const root = resolve(modules);
const { Object3D } = await import(pathToFileURL(join(root, 'three/build/three.module.js')));
const { VRMAimConstraint, VRMRotationConstraint, VRMRollConstraint } =
    await import(pathToFileURL(join(root, '@pixiv/three-vrm-node-constraint/lib/three-vrm-node-constraint.module.js')));
const expected = {
    rotation:[0.13315218108818463,0.13440171594361003,0.13502934633459196,0.9726118193047651],
    roll:[0.16398429487185212,0.01645331045313114,0.09846826724641843,0.9813982066195159],
    aim:[0.3137871277395974,0.03148372856638788,-0.015031579590582364,0.948852182858586]
};
for (const kind of Object.keys(expected)) {
    const parent = new Object3D(), source = new Object3D(), destination = new Object3D();
    parent.rotation.y = 0.3; parent.add(destination); source.position.set(2,1,3);
    destination.rotation.z = 0.2; source.rotation.x = 0.4;
    parent.updateMatrixWorld(true); source.updateMatrixWorld(true);
    const constraint = kind === 'rotation' ? new VRMRotationConstraint(destination,source) :
        kind === 'roll' ? new VRMRollConstraint(destination,source) : new VRMAimConstraint(destination,source);
    if (kind === 'roll') constraint.rollAxis = 'X';
    if (kind === 'aim') constraint.aimAxis = 'PositiveY';
    constraint.weight = 0.5; constraint.setInitState();
    source.rotation.x = 1; source.rotation.y = 0.5; source.updateMatrixWorld(true); constraint.update();
    destination.quaternion.toArray().forEach((value, i) => assert.ok(Math.abs(value - expected[kind][i]) < 1e-6));
}
console.log('three-vrm: rotation, roll and aim constraint quaternions match');
