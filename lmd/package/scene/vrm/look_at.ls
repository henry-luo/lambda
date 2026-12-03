// D9.3.4: map VRM 1.0 look-at angles to expression weights.
import transform: lambda.scene.transform

pub fn range_map(config, angle, default_scale=1, preserve_extensions=false, legacy_range=false) number^ {
    let checked = if (config != null and not (config is map)) raise error("vrm look-at: expected a range map")
    let maximum = if (config.inputMaxValue == null) 90.0 else config.inputMaxValue
    let scale = if (config.outputScale == null) default_scale else config.outputScale
    let fields = if (not transform.numeric(maximum) or maximum < 0 or (not legacy_range and maximum > 180) or not transform.numeric(scale))
        raise error("vrm look-at: invalid range map")
    let extensions = if (not preserve_extensions and config.extensions != null) raise error("vrm look-at: range extensions are unsupported");
    if (maximum == 0) (if (angle == 0) 0 else scale) else scale * min(abs(angle), maximum) / maximum
}

// Source validation preserves opaque extensions and accepts omitted optional fields.
pub fn check_source(config) bool^ {
    if (config == null) true else {
        let checked = if (not (config is map)) raise error("vrm look-at: invalid look-at object")
        let keys = [for (key, value in config) string(key)^]
        let checked_fields = if ((contains(keys,"type")^ and not contains(["bone","expression"],config.type)^) or
            (contains(keys,"offsetFromHeadBone")^ and not transform.vector(config.offsetFromHeadBone,3)^))
            raise error("vrm look-at: invalid source settings")
        let fields = ["rangeMapHorizontalInner","rangeMapHorizontalOuter","rangeMapVerticalUp","rangeMapVerticalDown"]
        let present = [for (field in fields where contains(keys,field)^) config[field]]
        let checked_ranges = [for (mapping in present,
            let range_keys = if (mapping is map) [for (key, value in mapping) string(key)^] else [],
            let checked_null = if (mapping == null or (contains(range_keys,"inputMaxValue")^ and mapping.inputMaxValue == null) or
                (contains(range_keys,"outputScale")^ and mapping.outputScale == null)) raise error("vrm look-at: invalid range map"))
            range_map(mapping,0,1,true)^];
        true
    }
}

// Validate the editable look-at profile using the same ranges as runtime sampling.
pub fn validate(config) bool^ {
    let checked = if (not (config is map) or not contains(["bone","expression"],config.type)^ or
        (config.offsetFromHeadBone != null and not transform.vector(config.offsetFromHeadBone,3)^) or
        config.extensions != null) raise error("vrm look-at: invalid or extended look-at")
    let ranges = [config.rangeMapHorizontalInner,config.rangeMapHorizontalOuter,
        config.rangeMapVerticalUp,config.rangeMapVerticalDown]
    let checked_ranges = [for (mapping in ranges) range_map(mapping,0)^];
    true
}

// Angles are in VRM look-at space, in degrees; positive yaw is left and positive pitch is down.
pub fn expression_weights(document, yaw, pitch) map^ {
    let checked = if (not transform.numeric(yaw) or not transform.numeric(pitch))
        raise error("vrm look-at: angles must be finite")
    let look = document.json.extensions.VRMC_vrm.lookAt
    let checked_type = if (not (look is map) or look.type != "expression")
        raise error("vrm look-at: expression look-at is required")
    let extensions = if (look.extensions != null) raise error("vrm look-at: extensions are unsupported")
    let inner = range_map(look.rangeMapHorizontalInner, yaw)^
    let horizontal = range_map(look.rangeMapHorizontalOuter, yaw)^
    let up = range_map(look.rangeMapVerticalUp, pitch)^
    let down = range_map(look.rangeMapVerticalDown, pitch)^;
    expression_from_ranges(yaw,pitch,horizontal,up,down)
}

pub fn expression_from_ranges(yaw, pitch, horizontal, up, down) map =>
    {lookLeft:if (yaw > 0) horizontal else 0, lookRight:if (yaw < 0) horizontal else 0,
     lookUp:if (pitch < 0) up else 0, lookDown:if (pitch > 0) down else 0}

// The caller supplies the live look-at-space world matrix, including the head rest rotation.
pub fn target_angles(space, target) map^ {
    let checked = if (not transform.vector(target, 3)^) raise error("vrm look-at: target must be a finite point")
    let inverse = transform.inverse(space)^
    let local = transform.point(inverse, target)^
    let horizontal = sqrt(local[0]*local[0] + local[2]*local[2])
    let valid = if (horizontal == 0 and local[1] == 0) raise error("vrm look-at: target coincides with the gaze origin");
    {yaw:math.atan2(local[0],local[2]) * 180.0 / math.pi,
     pitch:math.atan2(0.0-local[1],horizontal) * 180.0 / math.pi}
}

// The host supplies each eye's rest-local rotation and rest-parent world orientation.
pub fn bone_rotations(document: element, roles: map, yaw, pitch, frames: map) array^ {
    let checked_angles = if (not transform.numeric(yaw) or not transform.numeric(pitch))
        raise error("vrm look-at: angles must be finite")
    let look = document.json.extensions.VRMC_vrm.lookAt
    let checked_look = if (not (look is map) or look.type != "bone" or look.extensions != null)
        raise error("vrm look-at: supported bone look-at is required")
    let inner = range_map(look.rangeMapHorizontalInner,yaw,10)^
    let outer = range_map(look.rangeMapHorizontalOuter,yaw,10)^
    let up = range_map(look.rangeMapVerticalUp,pitch,10)^
    let down = range_map(look.rangeMapVerticalDown,pitch,10)^;
    bone_rotations_from_ranges(roles,yaw,pitch,frames,inner,outer,up,down)^
}

// Reuse the rest-frame transform for both linear VRM 1.0 and legacy curve maps.
pub fn bone_rotations_from_ranges(roles: map, yaw, pitch, frames: map, inner, outer, up, down) array^ {
    let checked = if (not all([for (value in [yaw,pitch,inner,outer,up,down]) transform.numeric(value)^]))
        raise error("vrm look-at: invalid mapped angles")
    let pitch_degrees = if (pitch < 0) 0-up else down
    let face = if (frames.faceWorld == null) [0,0,0,1] else frames.faceWorld
    let checked_face = if (not transform.vector(face,4)^ or abs(sum([for (x in face) x*x])-1)>0.00001)
        raise error("vrm look-at: invalid face orientation")
    let eyes = [for (role in ["leftEye","rightEye"] where roles[role] != null)
        {role:role,node:roles[role],frame:frames[role]}]
    let invalid = [for (eye in eyes where not (eye.frame is map and transform.vector(eye.frame.rest,4)^ and
        transform.vector(eye.frame.parentWorld,4)^ and abs(sum([for (x in eye.frame.rest) x*x])-1)<=0.00001 and
        abs(sum([for (x in eye.frame.parentWorld) x*x])-1)<=0.00001)) eye.role]
    let checked_frames = if (len(invalid) > 0) raise error("vrm look-at: invalid eye rest frame");
    [for (eye in eyes,
        let magnitude = if ((eye.role == "leftEye" and yaw >= 0) or (eye.role == "rightEye" and yaw < 0)) outer else inner,
        let yaw_degrees = if (yaw < 0) 0-magnitude else magnitude,
        let local = transform.quaternion_multiply(transform.quaternion_axis_angle([0,1,0],yaw_degrees*math.pi/180),
            transform.quaternion_axis_angle([1,0,0],pitch_degrees*math.pi/180)),
        let world = transform.quaternion_multiply(transform.quaternion_multiply(face,local),transform.quaternion_inverse(face)),
        let parent = eye.frame.parentWorld,
        let rotation = transform.quaternion_multiply(transform.quaternion_multiply(transform.quaternion_multiply(
            transform.quaternion_inverse(parent),world),parent),eye.frame.rest))
        {node:eye.node,role:eye.role,rotation:transform.quaternion_normalize(rotation)}]
}
