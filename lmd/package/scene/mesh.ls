// Indexed mesh construction shared by Scene3D demos and procedural models.
import v: .camera
import s: lambda.scene

fn sphere_point(latitude, longitude, rows, columns) array {
    let theta = math.pi * latitude / rows
    let phi = 2.0 * math.pi * longitude / columns;
    [sin(theta) * cos(phi), cos(theta), sin(theta) * sin(phi)]
}

pub fn grid_indices(rows,columns) => [for (j in 0 to (rows - 1), i in 0 to (columns - 1),
        let a = j * (columns + 1) + i, let b = a + columns + 1)
        *[a, a + 1, b, a + 1, b + 1, b]]

// the duplicated seam keeps triangles local in longitude; normals remain unit length.
pub fn sphere(id, rows, columns, colors = null) element^ {
    let positions = [for (j in 0 to rows) for (i in 0 to columns)
        *sphere_point(j, i, rows, columns)];
    s.geometry(positions, {id: id, normals: positions, indices: grid_indices(rows,columns),
        *: (if (colors != null) {colors: colors} else {})})
}

// minimal rotation follows the path tangent without introducing an arbitrary ring twist.
fn transport(normal,a,b) array^ {
    let cross = v.cross(a,b)
    let rotated = v.add(normal,v.add(v.cross(cross,normal),v.times(v.cross(cross,v.cross(cross,normal)),1.0/(1.0+v.dot(a,b)))));
    v.unit(v.subtract(rotated,v.times(b,v.dot(rotated,b))))
}
pub fn frames(points) array {
    let directions = [for (i in 0 to (len(points)-2)) v.unit(v.subtract(points[i+1],points[i]))]
    let tangents = [directions[0],*[for (i in 1 to (len(points)-2)) v.unit(v.add(directions[i-1],directions[i]))],directions[len(directions)-1]]
    let first = v.unit(v.cross(tangents[0],if (abs(tangents[0][1]) < 0.9) [0.0,1.0,0.0] else [0.0,0.0,1.0]));
    reduce([[{t:tangents[0],n:first}],*[for (i in 1 to (len(points)-1)) i]],(acc,i) =>
        [*acc,{t:tangents[i],n:transport(acc[len(acc)-1].n,acc[len(acc)-1].t,tangents[i])}])
}
pub fn arc_lengths(points) array => math.cumsum([0.0,*[for (i in 1 to (len(points)-1),let d=v.subtract(points[i],points[i-1])) sqrt(v.dot(d,d))]])
// a radius array shares plant taper geometry with constant-radius P7 tubes.
pub fn sweep(points,radius,segments,capped,distances=null,path_frames=null) map {
    let frames = if (path_frames == null) frames(points) else path_frames
    let radii = if (radius is array) radius else [for (p in points) radius]
    let along = if (distances != null) distances else arc_lengths(points)
    // Every side ring and both caps sample the same angles.
    let angles = [for (j in 0 to segments,let a=2.0*math.pi*j/segments) [cos(a),sin(a)]]
    let rings = [for (i,p in points,let frame=frames[i],let across=v.cross(frame.t,frame.n),
        let lo=max(0,i-1),let hi=min(len(points)-1,i+1),
        let slope=if (radius is array) (let delta=v.subtract(points[hi],points[lo]),(radii[hi]-radii[lo])/sqrt(v.dot(delta,delta))) else 0.0)
        for (j,a in angles,let normal=v.add(v.times(frame.n,a[0]),v.times(across,a[1])))
            {p:v.add(p,v.times(normal,radii[i])),n:if (slope == 0.0) normal else v.unit(v.subtract(normal,v.times(frame.t,slope))),uv:[float(j)/segments,along[i]]}]
    let row = segments+1
    // separate cap vertices retain axial normals without flattening the side shading.
    let caps = if (capped) [for (end in [0,len(points)-1],let normal=v.times(frames[end].t,if (end == 0) -1.0 else 1.0))
        *[{p:points[end],n:normal,uv:[0.5,0.5]},*[for (j,a in angles)
            {p:rings[end*row+j].p,n:normal,uv:[0.5+0.5*a[0],0.5+0.5*a[1]]}]]] else []
    let all_points = [*rings,*caps];
    {positions:[for (q in all_points) *q.p],normals:[for (q in all_points) *q.n],uvs:[for (q in all_points) *q.uv],
     indices:[*[for (i in 0 to (len(points)-2),j in 0 to (segments-1),let a=i*row+j,let b=a+row) *[a,a+1,b,b,a+1,b+1]],
        *(if (capped) [for (end in 0 to 1,let base=len(rings)+end*(segments+2)) for (j in 0 to (segments-1))
            *(if (end == 0) [base,base+j+2,base+j+1] else [base,base+j+1,base+j+2])] else [])]}
}
// concatenate indexed buffers once; offsets depend on vertices, not float entries.
pub fn merge(buffers) map {
    let offsets=math.cumsum([0,*[for (b in buffers) len(b.positions) div 3]]);
    {positions:[for (b in buffers) *b.positions],normals:[for (b in buffers) *b.normals],
     *:(if (len(buffers)>0 and all([for (b in buffers) b.uvs != null])) {uvs:[for (b in buffers) *b.uvs]} else {}),
     // vertex colours survive like UVs, only when every part carries them
     *:(if (len(buffers)>0 and all([for (b in buffers) b.colors != null])) {colors:[for (b in buffers) *b.colors]} else {}),
     indices:[for (i,b in buffers) *(b.indices + offsets[i])]}
}
