import s: lambda.scene
import glb: lambda.scene.glb

let track = s.track("cube.position", [0.0, 2.0], [0.0, 0.0, 0.0, 2.0, 4.0, 6.0], 'vector')^
let clip = s.clip("move", [track])^
let scene = s.scene([clip, s.group([], {id: "cube"})])
let json = parse(format(scene, 'gltf')^, 'json')^;
[len(json.animations), json.animations[0].name, json.animations[0].samplers[0].interpolation,
    json.animations[0].channels[0].target.path, type(glb.encode(scene)^)];
let geometry = s.geometry([0.0,0.0,0.0, 1.0,0.0,0.0, 0.0,1.0,0.0],
    {'morph-positions': [0.0,0.0,0.0, 0.0,0.0,1.0, 0.0,0.0,0.0]})
let face = s.mesh(geometry, s.material('basic'), {id: "face", 'morph-weights': [0.25]})
let expression = s.clip("expression", [s.track("face.morph-weights", [0.0,1.0], [0.0,1.0], 'vector')^])^
let morph_json = parse(format(s.scene([face, expression]), 'gltf')^, 'json')^;
[len(morph_json.meshes[0].primitives[0].targets), morph_json.nodes[0].weights,
    morph_json.animations[0].channels[0].target.path];
let skin_geometry = s.geometry([0.0,0.0,0.0, 1.0,0.0,0.0, 0.0,1.0,0.0],
    {'skin-indices':[0,0,0,0, 0,0,0,0, 0,0,0,0], 'skin-weights':[1.0,0.0,0.0,0.0, 1.0,0.0,0.0,0.0, 1.0,0.0,0.0,0.0]})
let bone = <bone id:"joint", position:[1.0,0.0,0.0]>
let rig = <skeleton id:"rig", position:[0.0,2.0,0.0], bone>
let skinned = s.mesh(skin_geometry, s.material('basic'), {skeleton:"rig", position:[2.0,0.0,0.0]})^
let inferred = s.scene([rig, skinned]);
type(glb.encode(inferred)^)
