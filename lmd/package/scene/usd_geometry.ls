// D10.1.11v2: convert USDA units once. The editable model uses metres and radians.
import u: .usd_layer
import t: .transform
import shapes: .shape
import poly: .polygon
import nurbs: .nurbs

pub let zero=[0.0,0.0,0.0]
let one=[1.0,1.0,1.0]
let identity=[0.0,0.0,0.0,1.0]
pub fn axis(k) array => if (k=="X") [1,0,0] else if (k=="Y") [0,1,0] else [0,0,1]
pub fn quaternion(q) array => if (q==null) identity else [q[1],q[2],q[3],q[0]]
fn rotation(key,v) array^ {
    let axes=slice(key,6)
    var m=t.matrix(zero,zero,one)^
    var i=0
    while (i<len(axes)) {
        let a=slice(axes,i,i+1)
        let angle=if (v is array) v[if (a=="X") 0 else if (a=="Y") 1 else 2] else v
        m=t.multiply(t.matrix(zero,axis(a)*(angle*math.pi/180.0),one)^,m)^
        i=i+1
    }
    return m
}
fn op(key,v,scale) array^ {
    if (key=="translate") t.matrix(v*scale,zero,one)^
    else if (key=="scale") t.matrix(zero,zero,v)^
    else if (key=="orient") t.compose(zero,quaternion(v),one)
    else if (key=="transform") [for (i,row in v) for (j,x in row) if (i==3 and j<3) x*scale else x]
    else if (starts_with(key,"rotate")^) rotation(key,v)^ else raise error("USD: unsupported transform operation "++key)
}
pub fn matrix(o,scale) array^ {
    let order=u.seq(o.v.xformOpOrder)
    var m=t.matrix(zero,zero,one)^
    var i=0
    while (i<len(order)^) {
        let k=order[i]
        if (k=="!resetXformStack!") { m=t.matrix(zero,zero,one)^ }
        else {
            let inv=starts_with(k,"!invert!")^
            let source=if (inv) slice(k,8) else k
            let valid=if (o.v[source]==null) raise error("USD: missing transform "++o.path++"."++source)
            let part=op(split(source,":")^[1],o.v[source],scale)^
            m=t.multiply(m,if (inv) t.inverse(part)^ else part)^
        }
        i=i+1
    }
    return m
}
pub fn pose(m) map^ {
    let p=slice(m,12,15)
    if (not t.decomposable_trs(m)^) {matrix:m} else {
        let q=t.quaternion_from_matrix(m)^
        let s=[for (i in 0 to 2) (if (i==0 and t.determinant(m)<0) -1 else 1)*sqrt(sum([for (j in 0 to 2) m[4*i+j]*m[4*i+j]]))];
        {position:p,quaternion:q,*:(if (any([for (x in s) abs(x-1.0)>0.000001])) {scale:s} else {})}
    }
}
pub fn faces(counts,ids) array^ {
    let valid=if (not (counts is array and ids is array) or sum(counts)!=len(ids) or any([for (n in counts) n<3]))
        raise error("USD: inconsistent polygon topology")
    let starts=[0,*math.cumsum(counts)^];
    [for (i,n in counts) slice(ids,starts[i],starts[i+1])]
}
pub let channels=[["uvs","uv","primvars:st","texCoord2f[]"],["uvs1","uv1","primvars:st1","texCoord2f[]"],
    ["normals","normal","normals","normal3f[]"],["colors","color","primvars:displayColor","color3f[]"]]
pub let domains={constant:'mesh',uniform:'face',vertex:'vertex',faceVarying:'corner'}
pub fn uv_keys(o) array^ {
    let keys=[for (k,b in o.bindings where starts_with(string(k),"primvars:")^ and
        contains(["texCoord2f[]","float2[]","texCoord2d[]","texCoord2h[]"],b.field.dtype)^) string(k)];
    unique([*[for (k in ["primvars:st","primvars:st1"] where contains(keys,k)^) k],*keys])
}
pub fn channel_key(o,c) any^ => if (c[0]=="uvs" or c[0]=="uvs1") uv_keys(o)^[if (c[0]=="uvs") 0 else 1]
    else if (c[0]=="normals" and o.v["primvars:normals"]!=null) "primvars:normals" else c[2]
fn streams(o) map^ {
    let pairs=[for (c in channels,let k=channel_key(o,c)^ where k!=null and o.v[k]!=null)
        *(let ids=o.v[k++":indices"],
          let mode=u.fallback(o.bindings[k].metadata.interpolation.field.value,if (k=="normals") "vertex" else "constant"),
          let domain=domains[mode],
          let valid=if (domain==null) raise error("USD: unsupported interpolation "++o.path++"."++k),
          [(c[0],o.v[k]),(c[1]++"Domain",domain),*if (ids==null) [] else [(c[1]++"Indices",ids)]])];
    map(pairs)
}
fn features(v) map^ {
    let runs=u.seq(v.creaseLengths),ids=u.seq(v.creaseIndices),weights=u.seq(v.creaseSharpnesses)
    let per_chain=len(runs)==len(weights)
    let corners=u.seq(v.cornerIndices),strength=u.seq(v.cornerSharpnesses)
    let valid=if (any([for (n in runs) n<2]) or sum(runs)!=len(ids) or
        (not per_chain and len(weights)!=len(ids)-len(runs)) or len(corners)!=len(strength))
        raise error("USD: inconsistent subdivision sharpness arrays")
    let offsets=if (len(runs)>0) [0,*math.cumsum(runs)^] else []
    let creases=[for (i,count in runs) for (j in 0 to (count-2),let a=offsets[i]+j)
        [ids[a],ids[a+1],weights[if (per_chain) i else a-i]]];
    {*:if (len(creases)==0) {} else {creases:creases},
     *:if (len(corners)==0) {} else {corners:[for (i,k in corners) [k,strength[i]]]},
     *:if (v.interpolateBoundary==null) {} else {boundary:if (v.interpolateBoundary=="edgeOnly") 'edge'
        else if (v.interpolateBoundary=="edgeAndCorner") 'corners' else 'none'}}
}
pub fn polygon(o,scale) map^ {
    let v=o.v
    let valid=if (o.bindings.points.field.dtype!="point3f[]" or not (v.points is array))
        raise error("USD: expected point3f[] points at "++o.path)
    let scheme=u.fallback(v.subdivisionScheme,"catmullClark");
    {positions:[for (p in v.points) p*scale],faces:faces(v.faceVertexCounts,v.faceVertexIndices)^,
        *:streams(o)^,*:features(v)^,*:if (v.holeIndices==null) {} else {holes:v.holeIndices},
        *:if (v.orientation=="leftHanded") {winding:'left'} else {},
        *:if (scheme=="none") {} else {subdivision:if (scheme=="catmullClark") 'catmull-clark' else symbol(scheme)}}
}
pub let analytic_keys=["points","pointWeights","curveVertexCounts","order","knots","ranges","uVertexCount","vVertexCount",
    "uOrder","vOrder","uRange","vRange","uKnots","vKnots","uForm","vForm","trimCurve:counts","trimCurve:orders",
    "trimCurve:vertexCounts","trimCurve:knots","trimCurve:ranges","trimCurve:points"]
pub fn geometry(o,scale) element^ {
    let v=o.v
    if (o.schema=="Cube") <geometry type:'box',size:one*(u.fallback(v.size,2)*scale)>
    else if (o.schema=="Sphere") {
        let b=shapes.sphere(16,32);
        <geometry type:'buffer',positions:b.positions*(2*u.fallback(v.radius,1)*scale),indices:b.indices,uvs:b.uvs,normals:b.normals>
    } else if (contains(["Cylinder","Capsule","Cone"],o.schema)^) {
        let capsule=o.schema=="Capsule"
        let h=scale*u.fallback(v.height,if (capsule) 1 else 2)/2
        let r=scale*u.fallback(v.radius,if (capsule) 0.5 else 1)
        let rings=if (capsule) [for (i in 0 to 7,let a=math.pi*i/16) [r*cos(a),h+r*sin(a)]]
        let profile=if (capsule) [[0,0-h-r],*[for (p in reverse(rings)^) [p[0],0-p[1]]],*rings,[0,h+r]]
            else [[0,0-h],[r,0-h],*if (o.schema=="Cone") [] else [[r,h]],[0,h]]
        let buf=shapes.revolve(profile)^
        let rotation=if (v.axis=="Y") zero else if (v.axis=="X") [0,0,0-math.pi/2] else [math.pi/2,0,0]
        let pos=t.points(t.matrix(zero,rotation,one)^,buf.positions)^;
        <geometry type:'buffer',positions:pos,indices:buf.indices>
    } else if (o.schema=="Mesh") <geometry type:'polygon',*:polygon(o,scale)^>
    else if (o.schema=="NurbsPatch" or o.schema=="NurbsCurves") {
        let attrs=map([for (k in analytic_keys where v[k]!=null)
            (k,if (k=="points") [for (p in v[k]) p*scale] else if (k=="uForm" or k=="vForm") symbol(v[k]) else v[k])]);
        <geometry type:if (o.schema=="NurbsPatch") 'nurbs-patch' else 'nurbs-curves',*:attrs>
    } else raise error("USD: unsupported geometry "++o.path)
}
pub fn buffer(g,options={}) element^ =>
    if (poly.editable(g)) poly.prepare(g,options)^.geometry
    else if (nurbs.analytic(g)) nurbs.tessellate(g,options)^.geometry else g
