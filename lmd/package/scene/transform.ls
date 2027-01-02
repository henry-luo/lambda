pub fn numeric(v) bool => v is number and abs(v) <= 3.4028234e38
pub fn vector(v, size) bool => v is array and len(v) == size and all([for (x in v) numeric(x)])

// Validate known glTF texture-transform fields while retaining unknown fields.
pub fn texture_transform_valid(mapping) bool^ {
    if (not (mapping is map)) false else {
        let fields = [for (key,value in mapping) string(key)^];
        (not contains(fields,"offset")^ or vector(mapping.offset,2)) and
        (not contains(fields,"scale")^ or vector(mapping.scale,2)) and
        (not contains(fields,"rotation")^ or numeric(mapping.rotation)) and
        (not contains(fields,"texCoord")^ or (mapping.texCoord is int and mapping.texCoord >= 0))
    }
}

// the linear determinant also decides winding when a transform is baked into geometry.
pub fn determinant(m) number => m[0] * (m[5] * m[10] - m[9] * m[6]) -
    m[4] * (m[1] * m[10] - m[9] * m[2]) + m[8] * (m[1] * m[6] - m[5] * m[2])
pub fn affine(m) bool^ => vector(m, 16) and m[3] == 0 and m[7] == 0 and m[11] == 0 and m[15] == 1 and
    abs(determinant(m)) >= 0.0000000001

// glTF permits signed or zero scale, but a node matrix must not contain shear.
pub fn decomposable_trs(m) bool^ {
    if (not vector(m,16) or m[3] != 0 or m[7] != 0 or m[11] != 0 or m[15] != 1) false
    else {
        let lengths = [for (c in 0 to 2) sqrt(sum([for (r in 0 to 2) m[c*4+r]*m[c*4+r]]))]
        let dots = [for (pair in [[0,1],[0,2],[1,2]], let a = lengths[pair[0]], let b = lengths[pair[1]])
            if (a == 0 or b == 0) 0 else abs(sum([for (r in 0 to 2) (m[pair[0]*4+r]/a)*(m[pair[1]*4+r]/b)]))];
        all([for (dot in dots) dot <= 0.00001])
    }
}

pub fn matrix(position, rotation, scale) array^ {
    let checked = if (not vector(position, 3) or not vector(rotation, 3) or not vector(scale, 3) or any([for (x in scale) x == 0]))
        raise error("scene: invalid transform")
    let cx = cos(rotation[0]), sx = sin(rotation[0])
    let cy = cos(rotation[1]), sy = sin(rotation[1])
    let cz = cos(rotation[2]), sz = sin(rotation[2]);
    [cy * cz * scale[0], (sx * sy * cz + cx * sz) * scale[0], (-cx * sy * cz + sx * sz) * scale[0], 0.0,
     -cy * sz * scale[1], (-sx * sy * sz + cx * cz) * scale[1], (cx * sy * sz + sx * cz) * scale[1], 0.0,
     sy * scale[2], -sx * cy * scale[2], cx * cy * scale[2], 0.0,
     position[0], position[1], position[2], 1.0]
}
pub fn multiply(a, b) array^ {
    let checked = if (not vector(a, 16) or not vector(b, 16)) raise error("scene: expected 4x4 matrices");
    [for (c in 0 to 3) for (r in 0 to 3) sum([for (k in 0 to 3) a[k * 4 + r] * b[c * 4 + k]])]
}
// the inverse of an affine matrix: the 3x3 adjugate over its determinant, then the translation
pub fn inverse(m) array^ {
    let checked = if (not affine(m)) raise error("scene: expected an invertible affine matrix")
    let d = determinant(m)
    let r = [(m[5] * m[10] - m[6] * m[9]) / d, (m[9] * m[2] - m[1] * m[10]) / d, (m[1] * m[6] - m[5] * m[2]) / d,
             (m[8] * m[6] - m[4] * m[10]) / d, (m[0] * m[10] - m[8] * m[2]) / d, (m[4] * m[2] - m[0] * m[6]) / d,
             (m[4] * m[9] - m[8] * m[5]) / d, (m[8] * m[1] - m[0] * m[9]) / d, (m[0] * m[5] - m[4] * m[1]) / d];
    [r[0], r[1], r[2], 0.0, r[3], r[4], r[5], 0.0, r[6], r[7], r[8], 0.0,
     0.0 - (r[0] * m[12] + r[3] * m[13] + r[6] * m[14]),
     0.0 - (r[1] * m[12] + r[4] * m[13] + r[7] * m[14]),
     0.0 - (r[2] * m[12] + r[5] * m[13] + r[8] * m[14]), 1.0]
}
pub fn point(m, p) array^ {
    let checked = if (not vector(m, 16) or not vector(p, 3)) raise error("scene: invalid matrix or point");
    [for (r in 0 to 2) m[r] * p[0] + m[4 + r] * p[1] + m[8 + r] * p[2] + m[12 + r]]
}

// validate a static buffer once; column operations use the native numeric array lanes.
pub fn points(m, coordinates) array^ {
    let checked=if (not vector(m,16) or not (coordinates is array) or len(coordinates)%3!=0 or
        not all(coordinates |> numeric(~))) raise error("scene: invalid matrix or position buffer")
    let count=len(coordinates) div 3
    let axes=[for (axis in 0 to 2) [for (i in 0 to (count-1)) coordinates[i*3+axis]]]
    let transformed=[for (r in 0 to 2) m[r]*axes[0]+m[4+r]*axes[1]+m[8+r]*axes[2]+m[12+r]];
    [for (i in 0 to (count-1)) *[transformed[0][i],transformed[1][i],transformed[2][i]]]
}

// upright scatter shares a cohort scale and needs only its varying yaw and position.
pub fn scatter(positions,yaws,scale:float) array^ {
    let checked=if (not (positions is array) or not (yaws is array) or len(positions)!=len(yaws) or
        not numeric(scale) or scale==0 or not all(yaws |> numeric(~)) or
        not all([for (p in positions) vector(p,3)])) raise error("scene: invalid scatter transforms");
    [for (i,p in positions,let angle=float(yaws[i]),let cy=cos(angle),let sy=sin(angle))
        [cy*scale,(0.0*sy+0.0)*scale,(-sy+0.0)*scale,0.0,
         -cy*0.0*scale,(-0.0*sy*0.0+1.0)*scale,(sy*0.0+0.0)*scale,0.0,
         sy*scale,-0.0*cy*scale,cy*scale,0.0,
         float(p[0]),float(p[1]),float(p[2]),1.0]]
}

// an affine axis extremum selects one endpoint per input axis; eight corner transforms are redundant.
pub fn bounds(m,lo,hi) map^ {
    let checked=if (not vector(m,16) or not vector(lo,3) or not vector(hi,3))
        raise error("scene: invalid matrix or bounds");
    {lo:[for (r in 0 to 2)
        m[r]*(if (m[r]<0) hi[0] else lo[0])+m[4+r]*(if (m[4+r]<0) hi[1] else lo[1])+
        m[8+r]*(if (m[8+r]<0) hi[2] else lo[2])+m[12+r]],
     hi:[for (r in 0 to 2)
        m[r]*(if (m[r]<0) lo[0] else hi[0])+m[4+r]*(if (m[4+r]<0) lo[1] else hi[1])+
        m[8+r]*(if (m[8+r]<0) lo[2] else hi[2])+m[12+r]]}
}

// [x, y, z, w] quaternions; the motion package's poses and retargeting use them
// axis is a unit vector, as for the scene's authored hinge descriptors.
pub fn quaternion_axis_angle(axis,angle) array => [*[for (x in axis) x*sin(angle/2.0)],cos(angle/2.0)]
pub fn quaternion_multiply(a, b) => [
    a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1],
    a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
    a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3],
    a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]]
// the inverse of a unit quaternion is its conjugate
pub fn quaternion_inverse(q) => [0.0 - q[0], 0.0 - q[1], 0.0 - q[2], q[3]]
pub fn quaternion_normalize(q) {
    let length = sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (length > 0) [q[0] / length, q[1] / length, q[2] / length, q[3] / length] else [0.0, 0.0, 0.0, 1.0]
}
// Extract the rotation used by glTF world-frame decomposition, including scaled ancestors.
pub fn quaternion_from_matrix(m) array^ {
    let checked = if (not vector(m,16)) raise error("scene: invalid rotation matrix")
    let scales = [for (c in 0 to 2) sqrt(sum([for (r in 0 to 2) m[c*4+r]*m[c*4+r]]))]
    let checked_scale = if (any([for (s in scales) s == 0])) raise error("scene: singular rotation matrix")
    let sx = if (determinant(m) < 0) 0-scales[0] else scales[0]
    let a = m[0]/sx, b = m[4]/scales[1], c = m[8]/scales[2]
    let d = m[1]/sx, e = m[5]/scales[1], f = m[9]/scales[2]
    let g = m[2]/sx, h = m[6]/scales[1], i = m[10]/scales[2]
    let trace = a+e+i;
    if (trace > 0) {
        let s = 0.5/sqrt(trace+1);
        [(h-f)*s,(c-g)*s,(d-b)*s,0.25/s]
    } else if (a > e and a > i) {
        let s = 2*sqrt(1+a-e-i);
        [0.25*s,(b+d)/s,(c+g)/s,(h-f)/s]
    } else if (e > i) {
        let s = 2*sqrt(1+e-a-i);
        [(b+d)/s,0.25*s,(f+h)/s,(c-g)/s]
    } else {
        let s = 2*sqrt(1+i-a-e);
        [(c+g)/s,(f+h)/s,0.25*s,(d-b)/s]
    }
}
pub fn quaternion_rotate(q, v) {
    // expand q * [v, 0] * conjugate(q) without allocating intermediate tuples.
    let x = q[0], y = q[1], z = q[2], w = q[3]
    let a = v[0], b = v[1], c = v[2]
    let px = w * a + x * 0.0 + y * c - z * b, py = w * b - x * c + y * 0.0 + z * a
    let pz = w * c + x * b - y * a + z * 0.0, pw = w * 0.0 - x * a - y * b - z * c
    let ix = 0.0 - x, iy = 0.0 - y, iz = 0.0 - z;
    [pw * ix + px * w + py * iz - pz * iy,
     pw * iy - px * iz + py * w + pz * ix,
     pw * iz + px * iy - py * ix + pz * w]
}
// a column-major affine matrix from a translation, a unit quaternion and a scale
pub fn compose(position, q, scale) {
    let x = q[0], y = q[1], z = q[2], w = q[3];
    [(1 - 2 * (y * y + z * z)) * scale[0], 2 * (x * y + w * z) * scale[0], 2 * (x * z - w * y) * scale[0], 0.0,
     2 * (x * y - w * z) * scale[1], (1 - 2 * (x * x + z * z)) * scale[1], 2 * (y * z + w * x) * scale[1], 0.0,
     2 * (x * z + w * y) * scale[2], 2 * (y * z - w * x) * scale[2], (1 - 2 * (x * x + y * y)) * scale[2], 0.0,
     position[0], position[1], position[2], 1.0]
}

// Shortest-path interpolation of unit quaternions, including nearly identical inputs.
pub fn quaternion_slerp(a, b, amount) array^ {
    let checked = if (not vector(a,4) or not vector(b,4) or not numeric(amount) or amount < 0 or amount > 1 or
        abs(sum([for (x in a) x*x])-1) > 0.00001 or abs(sum([for (x in b) x*x])-1) > 0.00001)
        raise error("scene: expected unit quaternions and interpolation in [0,1]")
    let cosine = sum([for (i in 0 to 3) a[i]*b[i]])
    let end = if (cosine < 0) [for (x in b) 0-x] else b
    let d = min(1,abs(cosine));
    if (d > 0.9995) quaternion_normalize([for (i in 0 to 3) a[i]+amount*(end[i]-a[i])])
    else {
        let theta = math.acos(d), denominator = sin(theta)
        let left = sin((1-amount)*theta)/denominator, right = sin(amount*theta)/denominator;
        quaternion_normalize([for (i in 0 to 3) left*a[i]+right*end[i]])
    }
}
