// D9.3.4: deterministic world-space VRM spring-joint step.
import t: lambda.scene.transform
import v: lambda.scene.camera

fn magnitude(a) number^ => sqrt(v.dot(a,a))
fn direction(a) array^ {
    let n = magnitude(a)^;
    if (n == 0) raise error("vrm spring: direction is undefined") else v.times(a,1.0/n)
}
// Shared shortest-arc rotation of two unit vectors.
pub fn between(a, b) array^ {
    let d = v.dot(a,b) + 1.0
    let xyz = if (d < 0.000001) (if (abs(a[0]) > abs(a[2])) [0-a[1],a[0],0] else [0,0-a[2],a[1]]) else v.cross(a,b);
    t.quaternion_normalize([xyz[0],xyz[1],xyz[2],if (d < 0.000001) 0 else d])
}
fn keep_length(point, origin, distance) array^ =>
    v.add(origin, v.times(direction(v.subtract(point,origin))^,distance))
fn nearest(point, collider) array^ {
    if (collider.type == "sphere") collider.center else {
        let axis = v.subtract(collider.tail,collider.center)
        let axis2 = v.dot(axis,axis)
        let ratio = if (axis2 == 0) 0 else max(0,min(1,v.dot(v.subtract(point,collider.center),axis)/axis2));
        v.add(collider.center,v.times(axis,ratio))
    }
}
fn collide(point, origin, distance, radius, colliders, index=0) array^ {
    if (index >= len(colliders)) point else {
        let c = colliders[index]
        let closest = nearest(point,c)^
        let separation = v.subtract(point,closest)
        let d = magnitude(separation)^
        let overlap = c.radius + radius - d
        let next = if (overlap <= 0) point else keep_length(v.add(point,v.times(direction(separation)^,overlap)),origin,distance)^;
        collide(next,origin,distance,radius,colliders,index+1)^
    }
}

// VRM 1.0 joint defaults and numeric bounds are shared by parsing and stepping.
pub fn settings(options: map) map^ {
    let stiffness = if (options.stiffness == null) 1.0 else options.stiffness
    let drag = if (options.dragForce == null) 0.5 else options.dragForce
    let gravity = if (options.gravityDir == null) [0,-1,0] else options.gravityDir
    let power = if (options.gravityPower == null) 0 else options.gravityPower
    let radius = if (options.hitRadius == null) 0 else options.hitRadius
    let keys = [for (key, value in options) string(key)]
    let supported = if (any([for (key in keys) not contains(
        ["stiffness", "dragForce", "gravityDir", "gravityPower", "hitRadius", "colliders"], key)]))
        raise error("vrm spring: unsupported joint option")
    let checked = if (not t.numeric(stiffness) or stiffness < 0 or not t.numeric(drag) or drag < 0 or drag > 1 or
        not t.vector(gravity,3)^ or not t.numeric(power) or power < 0 or not t.numeric(radius) or radius < 0)
        raise error("vrm spring: invalid joint state or parameters");
    {stiffness:stiffness,dragForce:drag,gravityDir:gravity,gravityPower:power,hitRadius:radius}
}

// Source validation preserves unknown fields while checking present known values.
pub fn source_joint_valid(source) bool^ {
    if (not (source is map)) false else {
        let fields = ["stiffness","dragForce","gravityDir","gravityPower","hitRadius"]
        let keys = [for (key,value in source) string(key)^]
        let nulls = any([for (key in fields where contains(keys,key)^) source[key] == null])
        let options = map([for (key in fields where contains(keys,key)^) (key,source[key])]);
        not nulls and (settings(options) ^ { null }) != null
    }
}
pub fn source_collider_shape_valid(shape) bool^ {
    if (not (shape is map)) false else {
        let keys = [for (key,value in shape) string(key)^]
        let kinds = [for (kind in ["sphere","capsule"] where contains(keys,kind)^) kind]
        if (len(kinds) != 1 or not (shape[kinds[0]] is map)) false else {
            let kind = kinds[0], data = shape[kind]
            let fields = [for (key,value in data) string(key)^]
            let vectors = if (kind == "capsule") ["offset","tail"] else ["offset"];
            all([for (field in vectors where contains(fields,field)^) t.vector(data[field],3)^]) and
                (not contains(fields,"radius")^ or (t.numeric(data.radius) and data.radius >= 0))
        }
    }
}

// All vectors and collider positions are world-space; restWorld maps the joint's rest-local space to world.
pub fn step(joint_state: map, frame: map, options: map, delta) map^ {
    let current = joint_state.current, previous = joint_state.previous, axis = joint_state.axis, initial = joint_state.restRotation
    let origin = frame.origin, matrix = frame.restWorld, bone_length = frame.length
    let parameters = settings(options)^
    let stiffness = parameters.stiffness, drag = parameters.dragForce, gravity = parameters.gravityDir
    let power = parameters.gravityPower, radius = parameters.hitRadius
    let colliders = if (options.colliders == null) [] else options.colliders
    let checked_options = if (frame.center != null) raise error("vrm spring: unsupported center space")
    let checked = if (not t.vector(current,3)^ or not t.vector(previous,3)^ or not t.vector(axis,3)^ or
        not t.vector(initial,4)^ or abs(v.dot(axis,axis)-1)>0.00001 or
        abs(sum([for (x in initial) x*x])-1)>0.00001 or not t.vector(origin,3)^ or
        not t.affine(matrix)^ or not t.numeric(bone_length) or bone_length <= 0 or
        not t.numeric(delta) or delta < 0 or not (colliders is array))
        raise error("vrm spring: invalid joint state or parameters")
    let bad_colliders = [for (c in colliders where not (c is map and contains(["sphere","capsule"], c.type)^ and
        t.vector(c.center,3)^ and (c.type != "capsule" or t.vector(c.tail,3)^) and
        t.numeric(c.radius)^ and c.radius >= 0 and c.inside == null and c.extensions == null)) c]
    let checked_colliders = if (len(bad_colliders) > 0) raise error("vrm spring: invalid collider");
    if (delta == 0) joint_state else {
        let world_origin = t.point(matrix,[0,0,0])^
        let world_axis = direction(v.subtract(t.point(matrix,axis)^,world_origin))^
        let inertia = v.times(v.subtract(current,previous),1-drag)
        let force = v.add(v.times(world_axis,stiffness*delta),v.times(gravity,power*delta))
        let predicted = keep_length(v.add(current,v.add(inertia,force)),origin,bone_length)^
        let tail = collide(predicted,origin,bone_length,radius,colliders)^
        let local = direction(t.point(t.inverse(matrix)^,tail)^)^
        let rotation = t.quaternion_multiply(initial,between(axis,local)^);
        {*:joint_state,previous:current,current:tail,rotation:rotation}
    }
}

// Initialize world-space tails from a rest-local child offset; calling again resets history.
pub fn initialize(frame: map, child, rest_rotation) map^ {
    let matrix = frame.restWorld
    let checked = if (not t.affine(matrix)^ or not t.vector(child,3)^ or not t.vector(rest_rotation,4)^ or
        abs(sum([for (x in rest_rotation) x*x])-1)>0.00001)
        raise error("vrm spring: invalid initial transform")
    let axis = direction(child)^
    let tail = t.point(matrix,child)^;
    {current:tail,previous:tail,axis:axis,restRotation:rest_rotation,rotation:rest_rotation}
}
// Store center motion separately so inertia follows the live center transform.
pub fn initialize_center(frame: map, child, rest_rotation, center) map^ {
    let checked = if (not t.affine(center)^) raise error("vrm spring: invalid center matrix")
    let initial = initialize(frame,child,rest_rotation)^;
    {*:initial,centerWorld:center}
}
pub fn step_center(joint_state: map, frame: map, options: map, delta, center) map^ {
    let previous_center = joint_state.centerWorld
    let checked = if (not t.affine(previous_center)^ or not t.affine(center)^)
        raise error("vrm spring: invalid center matrix");
    if (delta == 0) step(joint_state,frame,options,delta)^ else {
        let change = t.multiply(center,t.inverse(previous_center)^)^
        let moved = {*:joint_state,current:t.point(change,joint_state.current)^,
            previous:t.point(change,joint_state.previous)^}
        let advanced = step(moved,frame,options,delta)^;
        {*:advanced,centerWorld:center}
    }
}
