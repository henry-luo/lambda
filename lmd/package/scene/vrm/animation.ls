// D9.3.4: VRMA describes source-node animation over the retained GLB document.
import glb: lambda.scene.glb
import model: lambda.scene.model
import scene_animation: lambda.scene.animation
import humanoid: .humanoid_document
import transform: lambda.scene.transform
import motion: lambda.scene.motion
import projection: .projection
import avatar: lambda.scene.vrm
import expression: .expression

let gaze_presets = ["lookUp","lookDown","lookLeft","lookRight"]
fn expression_map(value, nodes, custom) map^ {
    let entries = if (value == null) {} else value
    let checked = if (not (entries is map)) raise error("vrma: expressions must be maps")
    let invalid = [for (key, binding in entries, let label = string(key)^ where
        (if (custom) contains(expression.preset_names,label)^ else not contains(expression.preset_names,label)^ or contains(gaze_presets,label)^) or
        not (binding is map and binding.node is int and binding.node >= 0 and binding.node < len(nodes)^) or
        binding.extensions != null) key]
    let checked_entries = if (len(invalid) > 0) raise error("vrma: invalid expression mapping");
    map([for (key, binding in entries) (string(key),binding.node)])
}
fn node_role(roles, node) any^ {
    let found = [for (role, index in roles where index == node) string(role)];
    if (len(found) == 0) null else found[0]
}
fn channel(item, samplers, nodes, roles, expressions, look_node) map^ {
    let target = item.target
    let node = target.node, path = target.path
    let checked = if (not (item is map and target is map and node is int and node >= 0 and node < len(nodes)^ and
        item.sampler is int and item.sampler >= 0 and item.sampler < len(samplers)^ and
        contains(["translation","rotation","scale","weights"],path)^))
        raise error("vrma: invalid animation channel")
    let role = node_role(roles,node)^
    // One glTF node may carry an expression translation and a separate gaze rotation.
    let expression_names = if (path == "translation") [for (key, value in expressions where value == node) string(key)] else []
    let is_gaze = look_node != null and look_node == node and path == "rotation"
    let checked_kind = if (role != null and not (path == "rotation" or (role == "hips" and path == "translation")))
        raise error("vrma: forbidden animation channel for mapped humanoid node");
    {node:node,path:path,sampler:item.sampler,role:role,expressions:expression_names,lookAt:is_gaze}
}
fn clip(animation, nodes, roles, expressions, look_node) map^ {
    let checked = if (not (animation is map and animation.samplers is array and animation.channels is array))
        raise error("vrma: invalid animation")
    let channels = [for (item in animation.channels) channel(item,animation.samplers,nodes,roles,expressions,look_node)^]
    let targets = [for (item in channels) string(item.node)^ ++ ":" ++ item.path]
    let checked_duplicates = if (len(unique(targets)) != len(targets)) raise error("vrma: duplicate animation target");
    {name:animation.name,channels:channels}
}
pub fn profile(document: element) map^ {
    let json = if (name(document) == 'glb-document' and document.json is map) document.json
        else raise error("vrma: expected a GLB document")
    let ext = if (json.extensions is map) json.extensions["VRMC_vrm_animation"] else null
    let checked = if (not (ext is map and ext.specVersion == "1.0")) raise error("vrma: expected VRMC_vrm_animation 1.0")
    let checked_ext = if (ext.extensions != null) raise error("vrma: unsupported animation extension")
    let nodes = if (json.nodes is array) json.nodes else if (json.nodes == null) [] else raise error("vrma: invalid nodes")
    let human = ext.humanoid
    let checked_human = if (human != null and not (human is map and human.humanBones is map))
        raise error("vrma: invalid humanoid")
    let no_eyes = if (human != null and (human.humanBones.leftEye != null or human.humanBones.rightEye != null))
        raise error("vrma: eye bones are controlled through look-at")
    let checked_human_ext = if (human.extensions != null) raise error("vrma: unsupported humanoid extension")
    let roles = if (human == null) {} else humanoid.nodes(human.humanBones,nodes)^
    let checked_hierarchy = if (human != null) humanoid.hierarchy(nodes,roles)^
    let exp = ext.expressions
    let checked_expressions = if (exp != null and not (exp is map)) raise error("vrma: invalid expressions")
    let checked_expr_ext = if (exp.extensions != null) raise error("vrma: unsupported expressions extension")
    let preset = expression_map(exp.preset,nodes,false)^
    let custom = expression_map(exp.custom,nodes,true)^
    let expressions = {*:preset,*:custom}
    let look = ext.lookAt
    let checked_look = if (look != null and (not (look is map) or
        (look.node != null and not (look.node is int and look.node >= 0 and look.node < len(nodes)^)) or
        (look.offsetFromHeadBone != null and not transform.vector(look.offsetFromHeadBone,3)^) or look.extensions != null))
        raise error("vrma: invalid look-at mapping")
    let animations = if (json.animations == null) [] else json.animations
    let checked_animations = if (not (animations is array)) raise error("vrma: invalid animation list")
    let clips = [for (animation in animations) clip(animation,nodes,roles,expressions,look.node)^];
    {humanoid:roles,preset:preset,custom:custom,lookAt:look,clips:clips}
}
pub fn parse_document(bytes: binary) element^ {
    let document = glb.parse_document(bytes)^
    let checked = profile(document)^;
    document
}
pub fn read_document(source) element^ {
    let document = glb.read_document(source)^
    let checked = profile(document)^;
    document
}

// The extension is interpreted above; remove only its required marker for the core glTF projection.
fn projection_bytes(document, bytes, source) binary^ {
    let resolved = glb.projection_bytes(document,bytes,source)^
    let required = document.json.extensionsRequired;
    if (required == null) resolved else if (not (required is array) or not all([for (name in required) name is string]))
        raise error("vrma: invalid required extension list")
    else if (not contains(required,"VRMC_vrm_animation")^) resolved else {
        let projected = glb.parse_document(resolved)^
        let remaining = [for (name in required where name != "VRMC_vrm_animation") name]
        let fields = map([for (key, value in projected.json where string(key)^ != "extensionsRequired") (string(key),value)])
        let json = if (len(remaining) == 0) fields else {*:fields,extensionsRequired:remaining};
        glb.write_document(glb.replace_json(projected,json)^)^
    }
}
fn is_mapped(channel) bool^ => channel.role != null or len(channel.expressions)^ > 0 or channel.lookAt
fn projected_clip(scene, source, index) map^ {
    let candidates = [for (node in model.nodes(scene)^ where name(node)^ == 'animation-clip' and
        node["gltf-animation"] == index) node]
    let selected = if (len(candidates) == 1) candidates[0] else null
    let tracks = if (selected == null) [] else content(selected)^
    let resolved = [for (i, channel in source.channels,
        let copies = [for (track in tracks where track["gltf-channel"] == i) track])
        {source:channel,track:if (len(copies) == 0) null else copies[0]}]
    let missing = [for (record in resolved where is_mapped(record.source)^ and record.track == null) record.source]
    let checked = if (len(candidates) > 1 or len(missing) > 0) raise error("vrma: animation projection is incomplete");
    {name:source.name,clip:selected,channels:resolved}
}
// Projection decodes glTF accessors through the common importer; source indices remain authoritative.
pub fn load(source, options = {}) map^ {
    let bytes = if (source is binary) source else input(source,'binary')^
    let document = parse_document(bytes)^
    let details = profile(document)^
    let source_uri = if (source is binary) options["source-uri"] else source
    let scene = glb.load(projection_bytes(document,bytes,source_uri)^,options)^
    let clips = [for (i, clip in details.clips) projected_clip(scene,clip,i)^];
    {document:document,scene:scene,profile:details,clips:clips}
}

// The VRMA gaze quaternion uses intrinsic YXZ, equivalent to extrinsic ZXY.
fn gaze_angles(q) map^ {
    let checked = if (not transform.vector(q,4)^) raise error("vrma: invalid gaze quaternion")
    let x = q[0], y = q[1], z = q[2], w = q[3]
    let sine = max(-1,min(1,2*(w*x-y*z)))
    let pitch = math.asin(sine)
    // At vertical pitch, use the stable YXZ gimbal-lock convention.
    let yaw = if (abs(sine) < 0.9999999) math.atan2(2*(w*y+x*z),1-2*(x*x+y*y))
        else math.atan2(2*(w*y-x*z),1-2*(y*y+z*z));
    {yaw:yaw*180/math.pi,pitch:pitch*180/math.pi,rotation:q}
}
// Samples are clamped at clip endpoints. Retargeting and playback remain separate.
pub fn sample(loaded: map, clip_index: int, seconds) map^ {
    let clips = loaded.clips
    let checked = if (not (clips is array and clip_index >= 0 and clip_index < len(clips)^) or
        not transform.numeric(seconds)) raise error("vrma: invalid clip or sample time")
    let clip = clips[clip_index]
    // Let bindings precede where in Lambda for-headers, so filter before sampling.
    let mapped = [for (record in clip.channels where is_mapped(record.source)^) record]
    let values = [for (record in mapped, let value = scene_animation.sample(record.track,seconds)^)
        {source:record.source,value:value}]
    let roles = loaded.profile.humanoid
    let role_pose = map([for (role, node in roles,
        let records = [for (value in values where value.source.role == string(role)^) value] where len(records) > 0)
        (string(role),map([for (value in records) (value.source.path,value.value)]))])
    let expressions = map([for (value in values) for (label in value.source.expressions)
        (label,max(0,min(1,value.value[0])))])
    let gaze = [for (value in values where value.source.lookAt) gaze_angles(value.value)^];
    {humanoid:role_pose,expressions:expressions,lookAt:if (len(gaze) == 0) null else gaze[0]}
}

fn floats(values) array^ => [for (value in values) float(value)^]
// Keep mapped joints and their intermediate ancestors; unrelated meshes do not define the rig.
fn rig_joint(nodes, index, included, by_node, prefix) element^ {
    let node = nodes[index]
    let checked = if (not (node is map) or node.matrix != null) raise error("vrma: matrix rest joints cannot be retargeted")
    let position = if (node.translation == null) [0,0,0] else node.translation
    let rotation = if (node.rotation == null) [0,0,0,1] else node.rotation
    let scale = if (node.scale == null) [1,1,1] else node.scale
    let checked_trs = if (not transform.vector(position,3)^ or not transform.vector(rotation,4)^ or
        abs(sum([for (x in rotation) x*x])-1)>0.00001 or not transform.vector(scale,3)^ or
        any([for (v in scale) v <= 0]) or scale[0] != scale[1] or scale[1] != scale[2])
        raise error("vrma: invalid or nonuniform retarget rest transform")
    let role = by_node[string(index)^]
    let children = if (node.children == null) [] else node.children;
    <joint name:(prefix ++ string(index)^), position:floats(position)^, quaternion:floats(rotation)^,
        scale:floats(scale)^, *:(if (role == null) {} else {humanoid:symbol(role)^}),
        *[for (child in children where contains(included,child)^) rig_joint(nodes,child,included,by_node,prefix)^]>
}
fn character(document, roles, clip, prefix) element^ {
    let nodes = document.json.nodes
    let parents = projection.parents(nodes)^
    let indices = [for (role, index in roles) index]
    let included = [for (i in 0 to len(nodes)^ - 1 where
        any([for (node in indices) projection.descends_from(node,i,parents,len(nodes)^)^])) i]
    let by_node = map([for (role, index in roles) (string(index)^,string(role)^)])
    let roots = [for (i in included where parents[string(i)^] == null) i]
    let skeleton = <skeleton *[for (i in roots) rig_joint(nodes,i,included,by_node,prefix)^]>
    let children = [skeleton, *(if (clip == null) [] else [clip])];
    <character source:'vrma',units:'m',*children>
}
// Retarget a fixed sample through the shared motion package; no interpolation is baked here.
pub fn retarget_sample(loaded: map, target_document: element, clip_index: int, seconds) map^ {
    let sampled = sample(loaded,clip_index,seconds)^
    let source_roles = loaded.profile.humanoid
    let source_nodes = loaded.document.json.nodes
    let parents = projection.parents(source_nodes)^
    let unmapped_ancestors = [for (record in loaded.clips[clip_index].channels where
        record.source.role == null and record.source.path != "weights" and
        any([for (role, node in source_roles)
            projection.descends_from(node,record.source.node,parents,len(source_nodes)^)^])) record.source.node]
    let checked_ancestors = if (len(unmapped_ancestors) > 0)
        raise error("vrma: animated unmapped humanoid ancestor is unsupported")
    let target_roles = avatar.humanoid_nodes(target_document)^
    let checked_target = avatar.check_humanoid_hierarchy(target_document)^
    let channels = [for (role, value in sampled.humanoid, let index = source_roles[string(role)^])
        <channel joint:("source-n" ++ string(index)^),
            *:(if (value.translation == null) {} else {position:floats(value.translation)^}),
            *:(if (value.rotation == null) {} else {quaternion:floats(value.rotation)^})>]
    let clip = <clip name:"vrma-sample",duration:0.0,times:[0.0],*channels>
    let from = character(loaded.document,source_roles,clip,"source-n")^
    let to = character(target_document,target_roles,null,"target-n")^
    let result = motion.retarget(clip,from,to)^
    let motion_channels = content(result)^
    let poses = [for (role, index in target_roles,
        let matches = [for (channel in motion_channels where channel.joint == "target-n" ++ string(index)^) channel]
        where len(matches) > 0, let channel = matches[0])
        {node:index,role:string(role)^,rotation:channel.quaternion,
            translation:channel.position}];
    {nodes:poses,expressions:sampled.expressions,lookAt:sampled.lookAt}
}

pub fn advance_springs(document, pose, states, steps) map^ {
    if (steps == 0) {states:states,rotations:[]} else {
        let next = avatar.spring_step_all(document,pose,states,1.0/60.0)^;
        if (steps == 1) next else advance_springs(document,pose,next.states,steps-1)^
    }
}
// Prepare all edits and the next caller-owned spring state before touching the scene.
pub fn target_frame(loaded: map, target: map, clip_index: int, seconds, options = {}) map^ {
    let sampled = retarget_sample(loaded,target.document,clip_index,seconds)^
    let destination = target.document.json.extensions.VRMC_vrm
    let preset = if (destination.expressions.preset is map) destination.expressions.preset else {}
    let custom = if (destination.expressions.custom is map) destination.expressions.custom else {}
    let missing = [for (key, value in sampled.expressions where preset[string(key)^] == null and custom[string(key)^] == null) key]
    let checked_expressions = if (len(missing) > 0) raise error("vrma: target avatar lacks an animated expression")
    let look = destination.lookAt
    let missing_look = if (sampled.lookAt != null and not (look is map))
        raise error("vrma: target avatar lacks look-at")
    let values = if (sampled.lookAt != null and look.type == "expression")
        avatar.look_at_values(target,sampled.expressions,sampled.lookAt.yaw,sampled.lookAt.pitch)^ else sampled.expressions
    let eyes = if (sampled.lookAt != null and look.type == "bone")
        (if (options.eye_frames is map) avatar.look_at_bone_rotations(target.document,sampled.lookAt.yaw,sampled.lookAt.pitch,options.eye_frames)^
            else raise error("vrma: bone look-at requires eye rest frames")) else []
    let unsupported_look = if (sampled.lookAt != null and not contains(["bone","expression"],look.type)^)
        raise error("vrma: unsupported target look-at")
    // Constraints observe the retargeted pose and override their destination rotations.
    let pose = map([for (node in sampled.nodes) (string(node.node)^,
        {*:(if (node.rotation == null) {} else {rotation:node.rotation}),
         *:(if (node.translation == null) {} else {translation:node.translation})})])
    let eye_pose = map([for (eye in eyes) (string(eye.node)^,{rotation:eye.rotation})])
    let live_pose = {*:pose,*:eye_pose}
    let solved = avatar.solve_constraints(target.document,live_pose)^
    let constraint_pose = map([for (item in solved, let previous = live_pose[string(item.node)^])
        (string(item.node)^,{*:(if (previous == null) {} else previous),rotation:item.rotation})])
    let spring_pose = {*:live_pose,*:constraint_pose}
    let steps = if (options["spring-steps"] == null) 0 else options["spring-steps"]
    let checked_steps = if (not (steps is int and steps >= 0 and steps <= 3))
        raise error("vrma: invalid spring step count")
    let springs = if (options.springs == true)
        (if (options["spring-states"] == null) avatar.spring_initialize_all(target.document,spring_pose)^
         else if (steps == 0) {states:options["spring-states"],rotations:options["spring-rotations"]}
         else advance_springs(target.document,spring_pose,options["spring-states"],steps)^)
        else {states:null,rotations:[]}
    let spring_rotations = if (springs.rotations == null) [] else springs.rotations
    let overridden = [*[for (item in solved) item.node],*[for (item in spring_rotations) item.node]]
    let rotations = [*[for (node in sampled.nodes where not contains(overridden,node.node)^)
        {node:node.node,rotation:if (node.rotation == null)
            (if (target.document.json.nodes[node.node].rotation == null) [0,0,0,1]
             else target.document.json.nodes[node.node].rotation) else node.rotation}],
        *[for (eye in eyes where not contains(overridden,eye.node)^) eye],
        *[for (item in solved where not contains([for (spring in spring_rotations) spring.node],item.node)^) item],
        *spring_rotations]
    let projected = avatar.constraint_targets(target,rotations)^
    let positions = map([for (node in sampled.nodes where node.translation != null) (string(node.node)^,node.translation)])
    let pose_edits = [for (node in projected) *[{id:node.id,attribute:"quaternion",value:node.rotation},
        *(if (positions[string(node.node)^] == null) [] else [{id:node.id,attribute:"position",value:positions[string(node.node)^]}])]]
    let expressions = expression.updates(target,values)^;
    {changes:[*pose_edits,*expression.edits(expressions)],states:springs.states,rotations:spring_rotations}
}
pub fn target_edits(loaded: map, target: map, clip_index: int, seconds, options = {}) array^ =>
    target_frame(loaded,target,clip_index,seconds,options)^.changes
pub pn apply_sample(owner, loaded: map, target: map, clip_index: int, seconds, options = {}) {
    let changes = target_edits(loaded,target,clip_index,seconds,options)^
    return expression.apply_edits(owner,changes)
}
pub pn apply_frame(owner, loaded: map, target: map, clip_index: int, seconds, options = {}) {
    let prepared = target_frame(loaded,target,clip_index,seconds,options)^
    let applied = expression.apply_edits(owner,prepared.changes)^
    return {states:prepared.states,rotations:prepared.rotations}
}
