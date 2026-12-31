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
;
// Meshes on one rig share a skin; more than 16 of them used to exceed the loader's skin quota.
fn nodes(n) any^ => [n, *[for (c in ((content(n)) ^ { [] })) *nodes(c)]]
fn by_tag(n, tag) => [for (v in ((nodes(n)) ^ { [] }) where ((name(v) == tag) ^ { false })) v]
fn skinned_mesh(rig_id, position) any^ => s.mesh(skin_geometry, s.material('basic'), {skeleton: rig_id, position: position})^
fn exported(scene) any^ => parse(format(scene, 'gltf')^, 'json')^
fn mesh_skins(json) => [for (n in json.nodes where n.mesh != null) n.skin]
fn matrices(json) => [for (a in json.accessors where a.type == "MAT4") a.count]
let crowd = s.scene([rig, *[for (i in 1 to 25) skinned_mesh("rig", [2.0,0.0,0.0])^]])
let crowd_json = exported(crowd)^
let reopened = glb.load(glb.encode(crowd)^, {id: "crowd"})^
let bound = [for (m in by_tag(reopened, 'mesh')) m.skeleton];
[len(crowd_json.skins), len(crowd_json.skins[0].joints), matrices(crowd_json), all([for (k in mesh_skins(crowd_json)) k == 0]),
    len(bound), len(by_tag(reopened, 'skeleton')), all([for (id in bound) id == by_tag(reopened, 'skeleton')[0].id])];
// An inferred bind depends on the mesh transform, so only equal transforms share.
let spread = exported(s.scene([rig, *[for (x in [0.0, 1.0, 0.0, 2.0]) skinned_mesh("rig", [x,0.0,0.0])^]]))^;
[len(spread.skins), mesh_skins(spread), matrices(spread)];
// Authored binds are equal whatever the mesh transform; equal binds on another skeleton stay apart.
fn bound_rig(id) => <skeleton id:id, <bone 'inverse-bind-matrix':[1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1]>>
let rigs = exported(s.scene([bound_rig("a"), bound_rig("b"),
    skinned_mesh("a", [0.0,0.0,0.0])^, skinned_mesh("b", [0.0,0.0,0.0])^, skinned_mesh("a", [3.0,0.0,0.0])^]))^;
[len(rigs.skins), mesh_skins(rigs), [for (k in rigs.skins) k.skeleton]]
