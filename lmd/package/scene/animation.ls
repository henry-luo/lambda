// S12.1.1v2/D9.5.4: clips are pure data; playback belongs to the declared document host.
import transforms: .transform
// Matches the native Scene3D track component budget.
pub let COMPONENT_LIMIT = 2048
pub let STREAM_LIMIT = 1048576

pub fn clip(label, tracks, options = {}) element => <'animation-clip' id: label, duration: -1.0, *: options, *tracks>
pub fn track(path, times, values, kind = 'number', options = {}) element =>
    <'keyframe-track' path: path, type: kind, times: times, values: values, *: options>

pub fn valid_track(n) bool^ {
    let kind = n.type
    let times = n.times, values = n.values
    let components = if (kind == 'quaternion') 4 else if (kind == 'color') 3
        else if (kind == 'vector' and times is array and values is array and len(times) > 0) len(values) / len(times) else 1
    let interpolation = if (n.interpolation == null) (if (kind == 'bool' or kind == 'string') 'discrete' else 'linear') else n.interpolation
    contains(['number', 'vector', 'color', 'quaternion', 'bool', 'string'], kind) and
        (n.path is string) and len(n.path) > 2 and
        (times is array) and len(times) > 0 and len(times) <= 1048576 and
        all([for (t in times) transforms.numeric(t)]) and
        (len(times) == 1 or all([for (i in ((1 to (len(times) - 1)) ^ { [] })) times[i] >= times[i - 1]])) and
        (values is array) and len(values) <= STREAM_LIMIT and components >= 1 and components <= COMPONENT_LIMIT and floor(components) == components and len(values) == len(times) * components and
        all([for (v in values) if (kind == 'bool') v is bool else if (kind == 'string') (v is string) and len(v) < 256 else transforms.numeric(v)]) and
        (kind != 'quaternion' or all([for (i in ((0 to (len(times) - 1)) ^ { [] })) sum([for (j in 0 to 3) values[i * 4 + j] ** 2]) > 0])) and
        (if (kind == 'quaternion') contains(['discrete', 'linear', 'hermite'], interpolation)
         else if (kind == 'bool' or kind == 'string') interpolation == 'discrete'
         else contains(['discrete', 'linear', 'smooth', 'bezier', 'hermite'], interpolation)) and
        (interpolation != 'hermite' or (n["in-tangents"] != null and n["out-tangents"] != null)) and
        all([for (key in ["in-tangents", "out-tangents"] where n[key] != null)
            (n[key] is array) and len(n[key]) <= STREAM_LIMIT and len(n[key]) == len(values) * (if (interpolation == 'hermite') 1 else 2) and all([for (v in n[key]) transforms.numeric(v)])])
}

// Evaluate core glTF STEP, LINEAR and CUBICSPLINE tracks at a fixed seconds.
pub fn sample(n: element, seconds) array^ {
    let valid = valid_track(n)^
    let checked = if (not valid or not transforms.numeric(seconds)) raise error("scene animation: invalid track or seconds")
    let times = n.times, values = n.values
    let method = if (n.interpolation == null) 'linear' else n.interpolation
    let checked_method = if (not contains(['discrete','linear','hermite'],method)^ or
        (len(times) > 1 and any([for (i in 1 to len(times)^ - 1) times[i] <= times[i-1]])))
        raise error("scene animation: unsupported interpolation or key times")
    let width: int = (len(values)^ div len(times)^)^
    let candidates = [for (i in 0 to len(times)^ - 1 where times[i] <= seconds) i]
    let left = if (len(candidates) == 0) 0 else candidates[len(candidates)^ - 1]
    let a = slice(values,left*width,(left+1)*width)^
    let right = min(left+1,len(times)^ - 1)
    let result = if (left == right or method == 'discrete' or seconds <= times[0]) a else {
        let b = slice(values,right*width,(right+1)*width)^
        let duration = times[right]-times[left]
        let u = (seconds-times[left])/duration;
        if (method == 'linear' and n.type == 'quaternion')
            transforms.quaternion_slerp(transforms.quaternion_normalize(a),transforms.quaternion_normalize(b),u)^
        else if (method == 'linear') [for (i in 0 to width-1) a[i]+(b[i]-a[i])*u]
        else {
            let p = u*u, q = p*u
            let h00 = 2*q-3*p+1, h10 = q-2*p+u, h01 = 0-2*q+3*p, h11 = q-p
            let outgoing = n["out-tangents"], incoming = n["in-tangents"];
            [for (i in 0 to width-1) h00*a[i]+h10*duration*outgoing[left*width+i]+
                h01*b[i]+h11*duration*incoming[right*width+i]]
        }
    };
    if (n.type == 'quaternion' and sum([for (x in result) x*x]) == 0)
        raise error("scene animation: quaternion sample has zero length")
    else if (n.type == 'quaternion') transforms.quaternion_normalize(result) else result
}
