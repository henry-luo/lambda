// Lottie properties have static values or a timeline of segments in composition frames.
import ease: lambda.slide.easing
import c: lambda.slide.common

fn segment(keys, t, lo, hi) any^ {
    let mid = (lo + hi) div 2
    if (hi - lo <= 1) lo
    else if (keys[mid].t <= t) segment(keys, t, mid, hi)
    else segment(keys, t, lo, mid)
}

fn component(v, axis) any^ => if (v is array) c.value(v[axis], v[0]) else v
fn progress(key, u, axis) any^ {
    if (key.h == 1 or u <= 0) 0.0
    else if (u >= 1 or key.o == null or key.i == null) u
    else {
        let curve = [component(key.o.x, axis), component(key.o.y, axis),
            component(key.i.x, axis), component(key.i.y, axis)]
        if (ease.valid(curve)) ease.sample(curve, u)^ else u
    }
}

// Path keyframes wrap the path object in a one-element array.
fn unwrap(v) any^ => if (v is array and len(v) == 1) v[0] else v
fn points(a, b, u) any^ => [for (j, pt in a) [for (axis, n in pt) ease.lerp(n, b[j][axis], u)]]
fn interpolate(key, a, b, u) any^ {
    let f = progress(key, u, 0)
    if (a is number and b is number) ease.lerp(a, b, f)
    else if (a is map and b is map and a.v is array and len(a.v) == len(b.v))
        {c:a.c, v:points(a.v,b.v,f), i:points(a.i,b.i,f), o:points(a.o,b.o,f)}
    else if (a is array and b is array and len(a) == len(b)) {
        // Motion tangents are offsets from the two endpoints, independent of easing.
        if (key["to"] is array and key.ti is array)
            [for (j, n in a) (1-f)**3*n + 3*(1-f)**2*f*(n + c.value(key["to"][j],0)) +
                3*(1-f)*f**2*(b[j] + c.value(key.ti[j],0)) + f**3*b[j]]
        else [for (j, n in a) ease.lerp(n, b[j], if (j == 0) f else progress(key,u,j))]
    } else a
}
fn sampled(keys, t) any^ {
    let index = segment(keys,t,0,len(keys))
    let key = keys[index]
    let next = keys[index + 1]
    let a = unwrap(c.value(key.s, if (index > 0) keys[index - 1].e else null))
    if (next == null or key.h == 1 or t <= key.t or next.t <= key.t) a
    else interpolate(key, a, unwrap(c.value(next.s,key.e)), (t-key.t)/(next.t-key.t))
}

pub fn value(prop, t, fallback = null) any^ {
    let k = prop.k
    if (prop == null) fallback
    else if (prop.s == true and prop.x != null and prop.y != null)
        [value(prop.x,t,0),value(prop.y,t,0)]
    else if (k is array and k[0] is map and k[0].t != null) sampled(k,t)
    else c.value(k,fallback)
}

pub fn opacity(prop,t) any^ => ease.clamp(value(prop,t,100) / 100.0)
pub fn pair(pt) any^ => string(pt[0]) ++ " " ++ string(pt[1])
pub fn transform(ks, t) any^ {
    let pos = value(ks.p, t, [0,0])
    let anchor = value(ks.a, t, [0,0])
    let scale = value(ks.s, t, [100,100])
    let angle = value(c.value(ks.r,ks.rz), t, 0)
    let skew = value(ks.sk, t, 0)
    let axis = value(ks.sa, t, 0)
    let parts = [if (pos[0] != 0 or pos[1] != 0) "translate(" ++ pair(pos) ++ ")",
        if (angle != 0) "rotate(" ++ string(angle) ++ ")",
        if (skew != 0) "rotate(" ++ string(axis) ++ ") skewX(" ++ string(-skew) ++ ") rotate(" ++ string(-axis) ++ ")",
        if (scale[0] != 100 or scale[1] != 100) "scale(" ++ pair([scale[0]/100.0,scale[1]/100.0]) ++ ")",
        if (anchor[0] != 0 or anchor[1] != 0) "translate(" ++ pair([-anchor[0],-anchor[1]]) ++ ")"];
    join([for (part in parts where part != null) part]," ")
}
