// Compare additive VRM material color factors with the pinned three-vrm implementation.
import assert from 'node:assert/strict';
import { resolve, join } from 'node:path';
import { pathToFileURL } from 'node:url';
const [modules] = process.argv.slice(2);
if (!modules) throw new Error('usage: node material_expression_oracle.mjs <node_modules>');
const root = resolve(modules);
const { MeshStandardMaterial, Color, Texture, Vector2 } = await import(pathToFileURL(join(root, 'three/build/three.module.js')));
const { VRMExpressionMaterialColorBind, VRMExpressionTextureTransformBind } = await import(pathToFileURL(join(root, '@pixiv/three-vrm-core/lib/three-vrm-core.module.js')));
const { MToonMaterial } = await import(pathToFileURL(join(root, '@pixiv/three-vrm-materials-mtoon/lib/three-vrm-materials-mtoon.module.js')));
const material = new MeshStandardMaterial();
material.color.setRGB(0.2, 0.4, 0.6); material.opacity = 0.8;
material.emissive.setRGB(0.1, 0.2, 0.3);
const binds = [
    new VRMExpressionMaterialColorBind({material, type:'color', targetValue:new Color(1,0,0), targetAlpha:0.4}),
    new VRMExpressionMaterialColorBind({material, type:'color', targetValue:new Color(0,1,0.6), targetAlpha:1}),
    new VRMExpressionMaterialColorBind({material, type:'emissionColor', targetValue:new Color(0.5,0.6,0.7), targetAlpha:1})
];
for (const bind of binds) bind.clearAppliedWeight();
binds[0].applyWeight(0.5); binds[1].applyWeight(0.25); binds[2].applyWeight(0.5);
function close(actual, expected) { actual.forEach((v,i) => assert.ok(Math.abs(v - expected[i]) < 1e-6)); }
close([...material.color.toArray(),material.opacity],[0.55,0.35,0.3,0.65]);
close(material.emissive.toArray(),[0.3,0.4,0.5]);
for (const bind of binds) bind.clearAppliedWeight();
close([...material.color.toArray(),material.opacity],[0.2,0.4,0.6,0.8]);
console.log('three-vrm: additive base and emissive material expression factors match');

const toon = new MToonMaterial();
toon.shadeColorFactor.setRGB(0.05,0.2,0.8);
const shade = new VRMExpressionMaterialColorBind({material:toon,type:'shadeColor',targetValue:new Color(1,0,0),targetAlpha:1});
shade.clearAppliedWeight(); shade.applyWeight(0.5);
close(toon.shadeColorFactor.toArray(),[0.525,0.1,0.4]);
shade.clearAppliedWeight(); close(toon.shadeColorFactor.toArray(),[0.05,0.2,0.8]);
console.log('three-vrm: additive MToon shade factor and reset match');

const rim = new VRMExpressionMaterialColorBind({material:toon,type:'rimColor',targetValue:new Color(0,1,0),targetAlpha:1});
rim.clearAppliedWeight(); rim.applyWeight(0.5);
close(toon.parametricRimColorFactor.toArray(),[0,0.5,0]);
rim.clearAppliedWeight(); close(toon.parametricRimColorFactor.toArray(),[0,0,0]);
console.log('three-vrm: additive MToon rim factor and reset match');

const matcap = new VRMExpressionMaterialColorBind({material:toon,type:'matcapColor',targetValue:new Color(1,0,0),targetAlpha:1});
matcap.clearAppliedWeight(); matcap.applyWeight(0.5);
close(toon.matcapFactor.toArray(),[1,0.5,0.5]);
matcap.clearAppliedWeight(); close(toon.matcapFactor.toArray(),[1,1,1]);
console.log('three-vrm: additive MToon MatCap factor and reset match');

const uvMaterial = new MeshStandardMaterial();
uvMaterial.map = new Texture();
const uvBind = new VRMExpressionTextureTransformBind({material:uvMaterial,
    scale:new Vector2(2,0.5),offset:new Vector2(0.25,0.1)});
uvBind.clearAppliedWeight(); uvBind.applyWeight(0.5);
close(uvMaterial.map.repeat.toArray(),[1.5,0.75]);
close(uvMaterial.map.offset.toArray(),[0.125,0.05]);
uvBind.clearAppliedWeight();
close(uvMaterial.map.repeat.toArray(),[1,1]); close(uvMaterial.map.offset.toArray(),[0,0]);
console.log('three-vrm: additive texture scale and offset factors match');
