// S9.1.2 / S12.1.1v5: edits replace analytic values. Only derived buffers reach Radiant.
import camera: .camera
import tr: .transform
import physics: lambda.physics

pub let recipes = [{tolerance:0.001,angle:0.08},{tolerance:0.01,angle:0.2},{tolerance:0.06,angle:0.45}]

pub fn analytic(g) bool => name(g) == 'geometry' and
    (g.type == 'nurbs-patch' or g.type == 'nurbs-curves')
fn attrs(g) map => map([for (key, v in g where key is symbol or key is string) (string(key),v)])
fn fallback(x,d) => if (x == null) d else x
fn form(x) int^ => if (x == null or x == 'open') 0 else if (x == 'closed') 1
    else if (x == 'periodic') 2 else raise error("nurbs: expected open, closed or periodic form")
fn stream(x) array^ => if (x == null) [] else if (x is array) x else raise error("nurbs: expected array")
fn rows(x,width) array^ {
    let a = stream(x)^
    if (not all([for (v in a) v is array and len(v) == width])) raise error("nurbs: invalid tuple width")
    else [for (v in a) *v]
}
// Each inner stream is flat, including for rectangular arrays supplied by the Mark reader.
fn packed(g) array^ {
    let surface = g.type == 'nurbs-patch'
    let valid = if (not analytic(g) or len(content(g)) != 0) raise error("nurbs: expected a leaf geometry")
    let axes = if (surface and (not (g.uVertexCount is int) or not (g.vVertexCount is int) or
        not (g.uOrder is int) or not (g.vOrder is int) or len(g.uKnots) != g.uVertexCount+g.uOrder or
        len(g.vKnots) != g.vVertexCount+g.vOrder)) raise error("nurbs: invalid patch dimensions or knot counts")
    let weights = if (g.pointWeights != null and len(g.pointWeights) != len(g.points))
        raise error("nurbs: one weight per control point is required")
    let counts = if (surface) [g.uVertexCount,g.vVertexCount] else stream(g.curveVertexCounts)^
    let orders = if (surface) [g.uOrder,g.vOrder] else stream(g.order)^
    let knots = if (surface) [*stream(g.uKnots)^,*stream(g.vKnots)^] else stream(g.knots)^
    let ranges = if (not surface) rows(g.ranges,2)^ else if (g.uRange == null and g.vRange == null) []
        else rows([g.uRange,g.vRange],2)^
    let forms = if (surface) [form(g.uForm)^,form(g.vForm)^] else [];
    [counts, orders, knots, ranges, rows(g.points,3)^, stream(g.pointWeights)^, forms,
        stream(g["trimCurve:counts"])^,stream(g["trimCurve:vertexCounts"])^,
        stream(g["trimCurve:orders"])^,stream(g["trimCurve:knots"])^,
        rows(g["trimCurve:ranges"],2)^,rows(g["trimCurve:points"],3)^]
}

fn kind(g) int => if (g.type == 'nurbs-patch') 1 else 0
pub fn validate(g) bool^ {
    let checked = math.nurbs(packed(g)^,[kind(g),0])^;
    true
}
fn checked(g) element^ {
    let ok = validate(g)^;
    g
}
pub fn patch(fields) element^ => checked(<geometry *:fields, type:'nurbs-patch'>)^
pub fn curves(fields) element^ => checked(<geometry *:fields, type:'nurbs-curves'>)^
pub fn evaluate(g,parameters) map^ {
    let surface = kind(g) == 1
    let u = if (surface) parameters.u else parameters.t
    let v = if (surface) parameters.v else 0
    let result = math.nurbs(packed(g)^,[kind(g),1,fallback(parameters.curve,0),u,v])^;
    {position:result[0],du:result[3],dv:if (surface) result[4] else null,
        normal:if (surface) result[2] else null,inside:result[5][0] == 1}
}

pub fn tessellate(g,options={}) map^ {
    let surface = kind(g) == 1
    let data = math.nurbs(packed(g)^,[kind(g),2,fallback(options.tolerance,0.001),
        fallback(options.angle,0.15),fallback(options.depth,10)])^
    let id = if (options.anonymous == true) null else g.id
    let geometry = <geometry type:'buffer', positions:data[0], indices:data[1],
        *:(if (id != null) {id:id} else {}),
        *:(if (surface) {normals:data[2],uvs:data[3]} else {})>;
    {geometry:geometry,parameters:data[4],source:g.id,topology:if (surface) 'mesh' else 'line-segments',
        vertices:len(data[0]) div 3, primitives:len(data[1]) div (if (surface) 3 else 2),
        sampled_deviation:data[5][0],sampled_angle:data[5][1]}
}

// Collision uses its own fixed recipe. Never put a collider under a distance-selected group.
pub fn collision(g,id,options={}) element^ {
    let valid = if (kind(g) != 1) raise error("nurbs: a curve needs an explicit solid collider")
    let b = tessellate(g,options)^.geometry;
    physics.geometry(id,'mesh',{vertices:b.positions,indices:b.indices})
}
pub fn levels(g,material,recipes,distances,options={}) element^ {
    let valid = if (not (recipes is array) or not (distances is array) or len(recipes) != len(distances) or
        len(recipes) < 1 or len(recipes) > 16 or distances[0] != 0 or
        any([for (i,d in distances) not tr.numeric(d) or (i>0 and d<=distances[i-1])]))
        raise error("nurbs: supply one recipe per increasing distance starting at zero")
    let mat = if (not (material is string or material is symbol)) raise error("nurbs: LOD needs a material resource ID")
    let groups = [for (r in recipes,let b=tessellate(g,{*:r,anonymous:true})^.geometry)
        if (kind(g)==1) <group <mesh material:material,b>> else <group <'line-segments' material:material,b>>];
    <lod hysteresis:0.1,*:options,distances:distances,*groups>
}

fn replace_at(values,index,value) array^ {
    let valid = if (not (index is int) or index < 0 or index >= len(values)) raise error("nurbs: index out of bounds");
    [for (i,v in values) if (i == index) value else v]
}
fn changed(g,changes) element^ => checked(<geometry *:{*:attrs(g),*:changes}>)^
pub fn update(g,change) element^ {
    let n = change.index
    if (change.field == 'point') changed(g,{points:replace_at(g.points,n,change.value)^})^
    else if (change.field == 'weight') {
        let w = if (g.pointWeights == null) [for (p in g.points) 1.0] else g.pointWeights
        changed(g,{pointWeights:replace_at(w,n,change.value)^})^
    } else if (change.field == 'trim') changed(g,{'trimCurve:points':replace_at(g["trimCurve:points"],n,change.value)^})^
    else if (contains(["knots","uKnots","vKnots","trimCurve:knots"],string(change.field))) {
        let key = string(change.field)
        changed(g,map([(key,replace_at(g[key],n,change.value)^)]))^
    } else raise error("nurbs: unknown editable field")
}

// Boehm insertion operates on homogeneous controls. Preserve other curves in a packed set.
fn insert_at(a,i,x) array^ => [*slice(a,0,i),x,*slice(a,i,len(a))]
pub fn insert_knot(g,axis,value,curve=0) element^ {
    let valid = validate(g)^
    let surface = kind(g) == 1
    let along_v = axis == 'v'
    let selected = if (surface) (if (along_v) 1 else 0) else curve
    let checked_axis = if ((surface and axis != 'u' and not along_v) or
        (not surface and (axis != 't' or not (curve is int) or curve < 0 or curve >= len(g.order))))
        raise error("nurbs: invalid insertion axis or curve")
    let sizes = if (surface) [g.uVertexCount,g.vVertexCount] else g.curveVertexCounts
    let orders = if (surface) [g.uOrder,g.vOrder] else g.order
    let n = sizes[selected], k = orders[selected]
    let before = if (surface or selected == 0) 0 else sum(slice(sizes,0,selected))
    let offset = if (before == 0) 0 else before + sum(slice(orders,0,selected))
    let knots = if (not surface) g.knots else if (along_v) g.vKnots else g.uKnots
    let local = slice(knots,offset,offset+n+k)
    let interior = if (not (value is number) or value <= local[k-1] or value >= local[n] or
        len([for (v in local where v == value) v]) >= k-1) raise error("nurbs: knot must be interior with multiplicity below degree")
    let span = len([for (v in local where v <= value) v])-1
    let revised = insert_at(knots,offset+span+1,value)^
    let stride = if (surface and not along_v) g.vVertexCount else 1
    let old = [for (i,p in g.points,let w=if (g.pointWeights == null) 1.0 else g.pointWeights[i])
        [p[0]*w,p[1]*w,p[2]*w,w]]
    let result = [for (i in 0 to (len(old)+stride-1),
        let j = if (surface and along_v) i%(n+1) else (i-before) div stride,
        let at = if (surface and along_v) i-(i div (n+1)) else i)
        if (j <= span-k+1) old[at] else if (j > span) old[at-stride] else
            (let alpha=(float(value)-local[j])/(local[j+k-1]-local[j]),
             [for (c in 0 to 3) (1.0-alpha)*old[at-stride][c]+alpha*old[at][c]])]
    let topology = if (not surface) {knots:revised, curveVertexCounts:replace_at(sizes,selected,n+1)^}
        else if (along_v) {vKnots:revised,vVertexCount:n+1} else {uKnots:revised,uVertexCount:n+1}
    changed(g,{*:topology,points:[for (p in result) [p[0]/p[3],p[1]/p[3],p[2]/p[3]]],
        *:(if (g.pointWeights == null) {} else {pointWeights:[for (p in result) p[3]]})})^
}

// Use the displayed triangle's barycentrics and original parameters, independent of material UVs.
pub fn hit(result,ray,world=null) any^ {
    let g = result.geometry
    let checked_kind = if (result.topology != 'mesh') raise error("nurbs: a surface pick requires a triangle mesh")
    let inv = if (world == null) null else tr.inverse(world)^
    let origin = if (inv == null) ray.origin else tr.point(inv,ray.origin)^
    let direction = if (inv == null) ray.direction else camera.subtract(tr.point(inv,camera.add(ray.origin,ray.direction))^,origin)
    let nearest = math.mesh_triangle_ray([g.positions,g.indices,null,null,null],origin,direction,1.0e30)^
    if (nearest == null) null else {
        let face = int(nearest[0])^
        let ids = [for (i in 0 to 2) g.indices[face*3+i]]
        let p = [for (i in ids) slice(g.positions,3*i,3*i+3)]
        let h = camera.triangle_hit({origin:origin,direction:direction},p[0],p[1],p[2])^
        if (h == null) null else {
            let uv = [for (d in 0 to 1) sum([for (i,j in ids) h.weights[i]*result.parameters[2*j+d]])];
            {source:result.source,triangle:face,distance:nearest[1],u:uv[0],v:uv[1],
                position:camera.add(ray.origin,camera.times(ray.direction,nearest[1]))}
        }
    }
}

// One native query owns the mesh seed, surface iteration and trim membership.
pub fn snap(g,result,ray,tolerance=1.0e-8) any^ {
    let check=if (kind(g)!=1 or result.source!=g.id or not tr.numeric(tolerance) or tolerance<=0)
        raise error("nurbs: invalid snap source or tolerance")
    let topology=if (result.topology!='mesh') raise error("nurbs: a surface pick requires a triangle mesh")
    let mesh=[result.geometry.positions,result.geometry.indices,result.parameters]
    let data=math.nurbs([*packed(g)^,mesh,ray.origin,ray.direction],[1,3,tolerance])^
    if (len(data)==0) null else {
        let stats=data[5];
        {source:g.id,u:stats[0],v:stats[1],distance:stats[2],position:data[0],normal:data[2],residual:stats[3]}
    }
}

pub fn read(source,format_type='mark') element^ {
    let opts = {type:format_type,flavor:'nurbs'}
    let g = if (source is binary) parse(source,opts)^ else input(source,opts)^;
    checked(g)^
}
pub fn encode(g,format_type='mark') any^ {
    let valid = validate(g)^;
    format(g,format_type)^
}

// Make closed, piecewise-linear trims from UV polygons. The first loop encloses the retained area.
pub fn trim(g,loops) element^ {
    let valid = if (kind(g) != 1 or not (loops is array) or any([for (loop in loops) len(loop)<3]))
        raise error("nurbs: expected patch trim polygons")
    let counts = [for (loop in loops) len(loop)+1]
    let values = [for (loop in loops, p in [*loop,loop[0]]) [p[0],p[1],1.0]]
    changed(g,{'trimCurve:counts':[for (loop in loops) 1],'trimCurve:vertexCounts':counts,
        'trimCurve:orders':[for (loop in loops) 2],'trimCurve:points':values,
        'trimCurve:ranges':[for (n in counts) [0.0,float(n-1)]],
        'trimCurve:knots':[for (n in counts) *[0.0,*[for (k in 0 to n-1) float(k)],float(n-1)]]})^
}
