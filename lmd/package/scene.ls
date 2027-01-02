// D9.3.4/S12.1.1v2: a source package builds values; the Radiant host owns GPU effects.
import model: lambda.scene.model
import transforms: lambda.scene.transform
import clips: lambda.scene.animation
import assets: lambda.scene.asset
import shapes: lambda.scene.shape
import environments: lambda.scene.environment
import effects: lambda.scene.effects
import post: lambda.scene.postprocessing
import particles: lambda.scene.particles

pub type Vector3 = [number, number, number]
pub type Matrix4 = number[]
pub type Scene = <scene>

pub fn scene(children, options = {}) element => <scene *: options, *children>
pub fn group(children, options = {}) element => <group *: options, *children>
pub fn lod(levels, distances, options = {}) element => <lod distances:distances, hysteresis:0.1, *:options, *levels>
pub fn camera(options = {}) element => <camera type: 'perspective', fov: 50.0, near: 0.1,
    far: 1000.0, position: [0.0, 0.0, 4.0], target: [0.0, 0.0, 0.0], *: options>
pub fn light(kind, options = {}) element => <light type: kind, color: "#ffffff", intensity: 1.0, *: options>
pub fn box(size = [1.0, 1.0, 1.0], options = {}) element => <geometry type: 'box', size: size, *: options>
pub fn plane(size = [1.0, 1.0, 1.0], options = {}) element => <geometry type: 'plane', size: size, *: options>
pub fn geometry(positions, options = {}) element => <geometry type: 'buffer', positions: positions, *: options>
// a unit-diameter sphere of `rings` bands and `segments` around, with normals and uvs
pub fn sphere(rings = 16, segments = 32, options = {}) element =>
    (let b = shapes.sphere(rings, segments), <geometry type: 'buffer', positions: b.positions, normals: b.normals,
        uvs: b.uvs, indices: b.indices, *: options>)
// a ready environment, 'room' (Three.js RoomEnvironment), 'sky', or 'image' (options.src names a
// Radiance HDR file); the scene names it by id (`environment` defaults to the kind) to take
// image-based light from it
pub fn environment(kind, options = {}) element^ {
    if (kind == 'room') environments.room(options)^
    else if (kind == 'sky') environments.sky(options)^
    else if (kind == 'image' and options.src != null) <environment id: string(options.id or "image"), *: options>
    else raise error("scene3d: unknown environment kind, or an image without src")
}
pub fn graph_material(nodes, surface, options = {}) element =>
    <material type:'graph', nodes:nodes, surface:surface, *:options>
pub fn material(kind = 'basic', options = {}) element => <material type: kind, color: "#ffffff", opacity: 1.0, *: options>
// SH1: GLSL bodies behind the host prefix, and the values of the uniforms they declare
pub fn shader_material(vertex, fragment, uniforms = {}, options = {}) element =>
    <material type: 'shader', vertex: vertex, fragment: fragment, uniforms: uniforms, *: options>
// SH5: a GPU simulation of `variables`, stepped every `timestep` seconds toward its numeric `time` uniform;
// with a `shader` option (SH12) that one fragment body computes every variable, each `variable` then without one
pub fn simulation(id, width, height, variables, uniforms = {time: 0.0}, options = {}) element =>
    <simulation id: id, width: width, height: height, uniforms: uniforms, *: options, *variables>
// SH8: a `width` × `height` texture that `children` (groups and drawables) are drawn into each frame, with the
// view's camera and lights, before the view; materials and effects sample it by naming its ID as a uniform.
// SH18: a null `width` and `height` leave the size to the options' `resolution-scale`, and `'after-view': true`
// draws it after the view, where its content may read the view's depth, for the postprocessing chain
pub fn picture(id, width, height, children, options = {}) element =>
    if (width == null and height == null) <picture id: id, *: options, *children>
    else <picture id: id, width: width, height: height, *: options, *children>
// one simulated quantity: RGBA records, `width` × `height` of them, computed by a fragment shader body
// (null under a joint simulation shader)
pub fn variable(name, shader, initial = null) element =>
    <variable name: name, *: (if (shader == null) {} else {shader: shader}), *: (if (initial == null) {} else {initial: initial})>
pub fn effect_material(kind, texture, uniforms = {}, options = {}) element^ => effects.material(kind, texture, uniforms, options)^
pub fn postprocessing(children) element => post.chain(children)
pub fn post_effect(kind, options = {}) element => post.effect(kind, options)
pub fn texture(source, options = {}) element => <texture src: source, *: options>
// static tags share reference and child construction; both inline values and resource IDs work.
fn drawable(kind, geometry, material, options, controls = []) element {
    let geometry_ref = geometry is string or geometry is symbol
    let material_ref = material is string or material is symbol
    let attrs = {*: options, *:(if (geometry_ref) {geometry: geometry} else {}), *:(if (material_ref) {material: material} else {})}
    let children = [*(if (geometry_ref) [] else [geometry]), *(if (material_ref) [] else [material])]
    if (kind == 'mesh') <mesh *: attrs, *children>
    else if (kind == 'points') <points *: attrs, *children>
    else if (kind == 'sprite') <sprite *: attrs, *children>
    else if (kind == 'line') <line *: attrs, *children>
    else if (kind == 'particle-emitter') <'particle-emitter' *: attrs, *[*children, *controls]>
    else <'line-segments' *: attrs, *children>
}
pub fn mesh(geometry, material, options = {}) element^ => drawable('mesh', geometry, material, options)
pub fn points(geometry, material, options = {}) element^ => drawable('points', geometry, material, options)
pub fn sprite(material, options = {}) element^ => drawable('sprite', geometry([0.0, 0.0, 0.0]), material, options)
pub fn line(geometry, material, options = {}) element^ => drawable('line', geometry, material, options)
pub fn line_segments(geometry, material, options = {}) element^ => drawable('line-segments', geometry, material, options)
// a native particle emitter: geometry and material as for a mesh (inline or by resource ID), emitter
// attributes in `options`, and its controls (particle_curve, particle_noise, particle_sheet, particle_trail,
// particle_collision); spawn commands go through lambda.scene.runtime.particle_commands
pub fn particle_emitter(geometry, material, options = {}, controls = []) element => drawable('particle-emitter', geometry, material, options, controls)
pub fn particle_curve(kind, times, values) element^ => particles.curve(kind, times, values)^
pub fn particle_noise(options = {}) element => particles.noise(options)
pub fn particle_sheet(options = {}) element => particles.sheet(options)
pub fn particle_trail(options = {}) element => particles.trail(options)
pub fn particle_collision(options = {}, shapes = []) element => particles.collision(options, shapes)
pub fn particle_plane(normal = [0.0, 1.0, 0.0], offset = 0.0) element => particles.plane(normal, offset)
pub fn particle_sphere(center = [0.0, 0.0, 0.0], radius = 1.0) element => particles.sphere(center, radius)
pub fn resources(children) element => <resources *children>
pub fn clip(label, tracks, options = {}) element^ => clips.clip(label, tracks, options)
pub fn track(path, times, values, kind = 'number', options = {}) element^ => clips.track(path, times, values, kind, options)
pub fn load(source, options = {}) element^ => assets.load(source, options)^
pub fn normalize(scene) element^ => model.normalize(scene)^
pub fn prepare(scene, options = {}) map^ => model.prepare(scene,options)^
// Validation shares admission with normalization without rebuilding the scene.
pub fn validate(scene) bool^ => model.validate(scene)^
pub fn transform(position = [0.0, 0.0, 0.0], rotation = [0.0, 0.0, 0.0], scale = [1.0, 1.0, 1.0]) array^ =>
    transforms.matrix(position, rotation, scale)^
pub fn multiply(a, b) array^ => transforms.multiply(a, b)^
pub fn point(matrix, position) array^ => transforms.point(matrix, position)^
