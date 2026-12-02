// STL, PLY, meshopt-compressed glTF with texture/emission/light extensions, and glTF/GLB export.
import s: lambda.scene
fn nodes(n) any^ => [n, *[for (c in ((content(n)) ^ { [] })) *nodes(c)]]
fn by_tag(n, tag) => [for (v in ((nodes(n)) ^ { [] }) where ((name(v) == tag) ^ { false })) v]
let dir = "test/demo/scene3d/assets/loading/"
let tetra = s.load(dir ++ "tetra.stl", {id: "tetra"})^;
let tetra_geometry = by_tag(tetra, 'geometry')[0];
[len(by_tag(tetra, 'mesh')), len(tetra_geometry.positions), slice(tetra_geometry.normals, 0, 3)];
let pyramid = s.load(dir ++ "pyramid.ply", {id: "pyramid"})^;
let pyramid_geometry = by_tag(pyramid, 'geometry')[0];
[len(pyramid_geometry.indices), len(pyramid_geometry.colors), len(pyramid_geometry.normals)];
let raw = input(dir ++ "pyramid.ply")^;
[name(raw), raw.format, raw.comments, [for (e in ((content(raw)) ^ { [] })) [name(e), e.count]], content(raw)[0].red];
let lit = s.load(dir ++ "lit.gltf", {id: "lit"})^;
let lit_geometry = by_tag(lit, 'geometry')[0];
let glow = [for (m in by_tag(lit, 'material') where m.name == "glow") m][0];
[len(lit_geometry.positions), slice(lit_geometry.uvs, 0, 4), glow.emissive, glow["emissive-intensity"]];
[for (l in by_tag(lit, 'light')) [l.id, l.type, l.name, l.intensity, l.distance, l.angle]];
let dark = s.load(dir ++ "lit.gltf", {id: "dark", lights: false})^;
len(by_tag(dark, 'light'));
let scene = s.scene([s.camera({id: "camera", position: [0.0, 1.0, 4.0]}), s.light('ambient', {intensity: 0.2}),
    s.light('point', {position: [0.0, 2.0, 2.0], distance: 10.0}), tetra, pyramid, lit], {camera: "camera"});
s.validate(scene)^;
let gltf = parse(format(scene, 'gltf')^, 'json')^;
[len(gltf.nodes), len(gltf.meshes), len(gltf.materials), gltf.extensionsUsed, len(gltf.extensions.KHR_lights_punctual.lights)];
// glTF light intensities are physical: the native point light leaves as π, the imported ones as authored (SP1)
[for (l in gltf.extensions.KHR_lights_punctual.lights) round(l.intensity * 1000) / 1000];
let shiny = parse(format(s.scene([s.camera({id: "c"}), s.mesh(s.box(), s.material('standard', {metalness: 0.75, roughness: 0.3}))],
    {camera: "c"}), 'gltf')^, 'json')^;
shiny.materials[0].pbrMetallicRoughness;
let glb = format(scene, 'glb')^;
[type(glb), len(glb) % 4];
// a back-facing spot cone wider than a right angle is not a light
(s.validate(s.scene([s.light('spot', {angle: 2.0})])) ^ { ^.message }) != true;
let rigged = parse(format(s.load("test/demo/scene3d/assets/loading/articulated.gltf", {id: "flag"})^, 'gltf')^, 'json')^;
len(rigged.skins) == 1 and len(rigged.animations) == 1 and
    rigged.meshes[0].primitives[0].attributes.JOINTS_0 != null and len(rigged.meshes[0].primitives[0].targets) == 2;
// glTF metallic-roughness materials arrive as standard ones with their maps, mask and tangents
let pbr = s.load("test/scene3d/assets/pbr/pbr.gltf", {id: "pbr"})^;
let keys = ["name", "type", "metalness", "roughness", "alpha-mode", "alpha-cutoff", "side", "normal-scale", "occlusion-strength",
    "emissive", "emissive-intensity"];
[for (m in by_tag(pbr, 'material')) [for (k in keys where m[k] != null) [k, m[k]]]];
[for (m in by_tag(pbr, 'material')) [for (k in ["texture", "metal-rough-texture", "normal-texture", "occlusion-texture", "emissive-texture"]) m[k] != null]];
[for (g in by_tag(pbr, 'geometry')) [len(g.tangents), slice(g.tangents, 0, 4), slice(g.uvs, 0, 4)]];
// and leave again as they came
let back = parse(format(s.scene([s.camera({id: "c"}), pbr], {camera: "c"}), 'gltf')^, 'json')^;
[back.materials[0].alphaMode, back.materials[0].alphaCutoff, back.materials[0].normalTexture.scale, back.materials[0].occlusionTexture.strength,
    back.materials[0].pbrMetallicRoughness.metallicRoughnessTexture != null, back.materials[0].emissiveTexture != null,
    back.meshes[0].primitives[0].attributes.TANGENT != null];
// float vertex colours outside [0,1] clamp with one warning instead of failing the load
let bright = s.load(dir ++ "bright.gltf", {id: "bright"})^;
let bright_colors = by_tag(bright, 'geometry')[0].colors;
[len(bright_colors), [for (c in bright_colors) round(c * 1000) / 1000]]
