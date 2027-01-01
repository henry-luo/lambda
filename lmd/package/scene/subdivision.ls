// D10.1.11v2: refine a polygon cage without changing its authored topology.
// One edge table drives both sides of each seam. Face-corner values stay local.
import cam: .camera

fn loop_weight(n) => 0.625-(0.375+0.25*cos(2*math.pi/n))**2
fn key(a,b) string => if (a<b) string(a)++"/"++string(b) else string(b)++"/"++string(a)
fn mean(values) array^ => [for (i,x in values[0]) sum([for (v in values) v[i]])/len(values)]
fn mix(a,b,w) array => if (w<=0) a else if (w>=1) b else a*(1-w)+b*w
fn decay(w) => if (w>=10) w else if (w>1) w-1 else 0
fn next_id(i,n) => if (i+1==n) 0 else i+1
fn prev_id(i,n) => if (i==0) n-1 else i-1
fn pairs(faces) array^ => [for (i,f in faces) for (j,a in f,
    let b=f[next_id(j,len(f))]) {a:a,b:b,k:key(a,b),face:i,opposite:f[prev_id(j,len(f))]}]
fn edges(mesh) array^ {
    let grouped=[for (p in pairs(mesh.faces)^ group by p.k as k into group)
        (let first=group[0],let other=group[1],let weight=mesh.creases[k],
        let valid=if (len(group)>2 or (other!=null and first.a!=other.b)) raise error("scene: nonmanifold subdivision edge "++k),
        {a:first.a,b:first.b,k:k,first:first,other:other,
            weight:if (other==null) 10 else if (weight==null) 0 else weight})]
    let valid=if (mesh.keep==null and len(mesh.creases)!=len([for (e in grouped where mesh.creases[e.k]!=null) e]))
        raise error("scene: crease is not an edge");
    [for (i,e in grouped) {*:e,id:len(mesh.points)+i}]
}
fn neighbours(edges) map^ {
    let items=[for (e in edges) for (p in [e.a,e.b]) {id:p,other:if (p==e.a) e.b else e.a,
        face:if (p==e.a) e.first.face else e.other.face,weight:e.weight,boundary:e.other==null}];
    map([for (item in items group by item.id as id into group) (string(id),group)])
}
fn vertex(mesh,i,p,ring,centres) array^ {
    if (mesh.linear or ring==null or (mesh.keep!=null and not contains(mesh.keep,i)^)) p else {
        let n=len(ring)
        let sharp=[for (e in ring where e.weight>0 order by e.weight desc) e]
        let boundary=[for (e in ring where e.boundary) e]
        let valid=if (len(boundary)!=0 and len(boundary)!=2) raise error("scene: disconnected boundary at vertex "++string(i))
        let corner=mesh.corners[string(i)]
        let fixed=(n==2 and len(boundary)==2 and mesh.boundary!='edge') or (corner!=null and corner>=1)
        let smooth=if (fixed or (len(sharp)>=2 and sharp[1].weight>=1)) p else {
            let nearby=mean([for (e in ring) mesh.points[e.other]])^
            if (mesh.loop) {
                let w=loop_weight(n);
                mix(p,nearby,w)
            } else {
                let avg=mean([for (e in ring) centres[e.face]])^;
                (avg+nearby+p*(n-2))/n
            }
        }
        let ridge=if (fixed or len(sharp)<2) smooth else mix(smooth,
            (p*6+mesh.points[sharp[0].other]+mesh.points[sharp[1].other])/8,sharp[1].weight)
        let w=if (len(sharp)<3) 0 else sharp[2].weight;
        mix(ridge,p,if (corner!=null and corner>w) corner else w)
    }
}
fn midpoint(mesh,e,centres) array^ {
    let sum_ab=mesh.points[e.a]+mesh.points[e.b]
    let split=sum_ab/2
    if (mesh.linear or e.weight>=1) split else {
        let smooth=if (mesh.loop) (sum_ab*3+mesh.points[e.first.opposite]+mesh.points[e.other.opposite])/8
            else (sum_ab+centres[e.first.face]+centres[e.other.face])/4;
        mix(smooth,split,e.weight)
    }
}
// The same child ordering is used for geometry and independently indexed corner data.
fn children(f,m,c,loop) array^ {
    if (loop) [[f[0],m[0],m[2]],[f[1],m[1],m[0]],[f[2],m[2],m[1]],m]
    else [for (i,x in f) [x,m[i],c,m[prev_id(i,len(f))]]]
}
fn refine(mesh) map^ {
    let table=edges(mesh)^
    let near=neighbours(table)^
    let ids=map([for (e in table) (e.k,e.id)])
    let centres=if (mesh.loop) [] else [for (f in mesh.faces) mean([for (index in f) mesh.points[index]])^]
    let base=len(mesh.points)+len(table)
    let check=if (base+len(centres)>262144) raise error("scene: subdivision vertex quota exceeded")
    let points=[*[for (i,p in mesh.points) vertex(mesh,i,p,near[string(i)],centres)^],
        *[for (e in table) midpoint(mesh,e,centres)^],*centres]
    let faces=[for (i,f in mesh.faces,
        let mid=[for (j,a in f) ids[key(a,f[next_id(j,len(f))])]]) *children(f,mid,base+i,mesh.loop)^]
    let attrs=[for (f in mesh.attrs,
        let mid=[for (j,v in f) (v+f[next_id(j,len(f))])/2]) *children(f,mid,mean(f)^,mesh.loop)^]
    let origin=[for (i,f in mesh.faces) for (j in 1 to (if (mesh.loop) 4 else len(f)^)) mesh.origin[i]]
    let creases=map([for (e in table where e.weight>1 and e.other!=null) for (v in [e.a,e.b]) (key(v,e.id),decay(e.weight))])
    let corners=map([for (k,w in mesh.corners where w>1) (string(k),decay(w))]);
    {*:mesh,points:points,faces:faces,attrs:attrs,origin:origin,creases:creases,corners:corners}
}
fn finish(m,layout) map^ {
    let vertices=[for (f in m.faces) *f]
    let offsets=[0,*math.cumsum([for (f in m.faces) len(f)])^]
    let xyz=[for (v in m.points) *slice(v,0,3)]
    let sides=pairs(m.faces)^
    let edge_ids=map([for (i,k in unique([for (p in sides) p.k])) (k,i)])
    let edge_list=[for (i,p in sides) if (m.creases[p.k]!=null) len(edge_ids)+i else edge_ids[p.k]]
    let smooth=math.mesh_polygon_normals([xyz,vertices,edge_list,offsets,[for (f in m.faces) if (m.linear) 0 else 1]])^[0]
    let corner_values=[for (f in m.attrs) for (v in f) v]
    let streams=map([for (s in layout) (s.key,[for (j,id in vertices)
        *slice(if (s.vertex) m.points[id] else corner_values[j],s.start,s.start+s.width)])]);
    {points:[for (v in m.points) slice(v,0,3)],faces:m.faces,origin:m.origin,
        channels:{*:streams,normals:if (m.left) smooth*(-1) else smooth}}
}
// Stationary subdivision masks give the exact limit of a vertex. Semi-sharp
// rules must decay before these masks apply. Catmull-Clark needs quad rings.
fn stationary(m,i,ring) bool^ {
    let w=m.corners[string(i)];
    (w==null or w>=10 or w==0) and all([for (e in ring) (e.weight==0 or e.weight>=10) and
        (m.loop or e.face==null or len(m.faces[e.face])==4)])
}
fn limit_point(m,i,ring) array^ {
    let p=m.points[i],n=len(ring)
    let sharp=[for (e in ring where e.weight>=10) m.points[e.other]]
    if (m.linear or n==0 or m.corners[string(i)]>=10 or len(sharp)>2 or
        (n==2 and m.boundary!='edge' and all([for (e in ring) e.boundary]))) p
    else if (len(sharp)==2) (p*4+sharp[0]+sharp[1])/6
    else {
        let near=mean([for (e in ring) m.points[e.other]])^
        if (m.loop) {
            let w=loop_weight(n);
            mix(p,near,w/(w+0.375))
        } else {
            let diagonal=mean([for (e in ring,let f=m.faces[e.face],let k=index_of(f,i)^)
                m.points[f[(k+2)%4]]])^;
            (p*n+near*4+diagonal)/(n+5)
        }
    }
}
// Keep a full ring around the chosen face. Only these vertices influence
// its descendants. The artificial outer boundary is never used as a stencil.
fn patch(m,id) map^ {
    let f=m.faces[id]
    let faces=[f,*[for (k,row in m.faces where k!=id and any([for (v in row) contains(f,v)^])) row]];
    {*:m,faces:faces,attrs:[],keep:f}
}
// Each scalar carries its value and its derivatives in the original chart.
let one=[1,0,0]
fn product(a,b) array => [a[0]*b[0],a[1]*b[0]+a[0]*b[1],a[2]*b[0]+a[0]*b[2]]
fn child_chart(loop,u,v) array {
    let x=u*2,y=v*2
    if (loop) {
        if (x[0]+y[0]<=1) [0,x,y] else if (x[0]>=1) [1,y,one*2-x-y]
        else if (y[0]>=1) [2,one*2-x-y,x] else [3,x+y-one,one-x]
    } else if (y[0]<=1) (if (x[0]<=1) [0,x,y] else [1,y,one*2-x])
    else if (x[0]>=1) [2,one*2-x,one*2-y] else [3,one*2-y,x]
}
fn ring_links(m,i,ring) map^ => map([for (e in ring,let f=m.faces[e.face],let j=index_of(f,i)^)
            (string(e.other),{next:f[prev_id(j,len(f))],diagonal:f[(j+2)%len(f)]})])
fn regular(m,i,ring) bool^ {
    let n=len(ring),b=len([for (e in ring where e.boundary) e])
    let sharp=[for (e in ring where e.weight>=10) e.other]
    if (not stationary(m,i,ring)^ or m.corners[string(i)]!=null) { return false }
    if (b>0) { return b==2 and len(sharp)==2 and n==(if (m.loop) 4 else 3) }
    if (n!=(if (m.loop) 6 else 4)) { return false }
    if (len(sharp)!=2) { return len(sharp)==0 }
    // A straight permanent crease is a regular boundary for each side.
    // Walk half the ring to distinguish opposite edges from a crease turn.
    let links=ring_links(m,i,ring)^
    var axis=sharp[0]
    var j=0
    while (j<n div 2) {
        axis=links[string(axis)].next
        j=j+1
    }
    return axis==sharp[1]
}
fn falling(x,i) array => if (i==0) one else product(falling(x,i-1),(x-one*(i-1))/i)
fn cubic(x,i) array^ {
    let terms=[for (k in [0,1,3,4] where i!=k) (x-one*k)/(i-k)];
    product(terms[0],product(terms[1],terms[2]))
}
fn sample_result(m,p,du,dv) map^ {
    let normal=cam.cross(du,dv)
    let size=sqrt(sum(normal*normal));
    {position:slice(p,0,3),du:du,dv:dv,normal:if (size>0) normal*(if (m.left) -1 else 1)/size}
}
// On regular charts the patch is bicubic or triangular quartic. Interpolate
// its polynomial from exact dyadic limit samples, including the gradient.
fn polynomial(m,u,v) map^ {
    let chart=if (m.loop) [[0,0],[4,0],[0,4]] else [[0,0],[4,0],[4,4],[0,4]]
    let first=refine({*:m,attrs:[chart]})^
    let second=refine({*:first,keep:unique([for (j in 0 to 3) *first.faces[j]])})^
    let near=neighbours(edges(second)^)^
    let grid=map([for (k,uv in second.attrs) for (j,xy in uv) (string(int(xy[0]+xy[1]*5)),second.faces[k][j])])
    let ticks=if (m.loop) [0,1,2,3,4] else [0,1,3,4]
    let x=u*4,y=v*4
    let weights=[for (i in ticks) for (j in ticks where not m.loop or i+j<=4)
        (let id=grid[string(i+j*5)],let p=limit_point(second,id,near[string(id)])^,
         let w=if (m.loop) product(product(falling(x,i),falling(y,j)),falling(one*4-x-y,4-i-j))
             else product(cubic(x,i),cubic(y,j)),{p:p,w:w})]
    let sums=[for (k in 0 to 2) [for (d in 0 to 2) sum([for (s in weights) s.p[d]*s.w[k]])]];
    sample_result(m,sums[0],sums[1],sums[2])^
}
// The two first Fourier modes of a closed smooth ring span the tangent
// plane even where the original chart's derivatives vanish or diverge.
fn vertex_normal(m,i,ring) any^ {
    if (m.corners[string(i)]!=null or any([for (e in ring) e.weight>0 or e.face==null])) { return null }
    else {
        let n=len(ring),angle=2*math.pi/n,c=cos(angle)
        let divisor=1+c+sqrt((c+9)*(c+1))
        let links=ring_links(m,i,ring)^
        var axis=ring[0].other
        var a=[0,0,0]
        var b=[0,0,0]
        var j=0
        while (j<n) {
            let link=links[string(axis)],t=j*angle
            let edge=m.points[axis]-m.points[i]
            let d=if (m.loop) [0,0,0] else (m.points[link.diagonal]-m.points[i])/divisor
            a=a+edge*cos(t)+d*(cos(t)+cos(t+angle))
            b=b+edge*sin(t)+d*(sin(t)+sin(t+angle))
            axis=link.next
            j=j+1
        }
        return sample_result(m,m.points[i],a,b)^.normal
    }
}
fn surface_at(mesh,q) map^ {
    let face=index_of(mesh.origin,q.face)^
    let f=mesh.faces[face]
    let check=if (not (q.face is int) or face==null or face<0 or not (q.sector is int) or q.sector<0 or
        q.sector>=len(f) or ((len(f)==4 or mesh.loop) and q.sector!=0) or
        not all([for (a in [q.u,q.v]) a is number and a>=0 and a<=1]) or (mesh.loop and q.u+q.v>1))
        raise error("scene: invalid subdivision chart or face")
    var m=patch(mesh,face)^
    var u=[q.u,1,0]
    var v=[q.v,0,1]
    if (not mesh.loop and len(f)!=4) { m=patch(refine(m)^,q.sector)^ }
    if (m.linear) {
        let p=[for (id in m.faces[0]) m.points[id]]
        let a=mix(p[0],p[1],q.u),b=mix(p[3],p[2],q.u)
        return sample_result(m,mix(a,b,q.v),mix(p[1]-p[0],p[2]-p[3],q.v),b-a)^
    }
    var depth=0
    while (depth<64) {
        let near=neighbours(edges(m)^)^
        let ids=m.faces[0]
        if (all([for (i in ids) regular(m,i,near[string(i)])^])) { return polynomial(m,u,v)^ }
        let index=if (v[0]==0 and u[0]==0) 0 else if (u[0]==1 and v[0]==0) 1
            else if (v[0]==1 and u[0]==0) len(ids)^-1 else if (v[0]==1 and u[0]==1) 2
        if (index!=null) {
            let i=ids[index],ring=near[string(i)]
            if (stationary(m,i,ring)^ and not regular(m,i,ring)^) {
                // An extraordinary corner need not have finite chart derivatives.
                return {position:limit_point(m,i,ring)^,du:null,dv:null,normal:vertex_normal(m,i,ring)^}
            }
        }
        let next=child_chart(mesh.loop,u,v)
        m=patch(refine(m)^,next[0])^
        u=next[1]
        v=next[2]
        depth=depth+1
    }
    raise error("scene: subdivision chart isolation exceeded")
}
// If a semi-sharp feature survives the display depth, only its incident
// ring is needed for the remaining nonstationary subdivision steps.
fn vertex_at_limit(mesh,i,ring) array^ {
    if (mesh.linear or ring==null or stationary(mesh,i,ring)^) { return limit_point(mesh,i,ring)^ }
    var m={*:mesh,keep:[i],attrs:[]}
    var current=ring
    while (not stationary(m,i,current)^) {
        let local=[for (f in m.faces where contains(f,i)^) f]
        m=refine({*:m,faces:local})^
        current=neighbours(edges(m)^)^[string(i)]
    }
    return limit_point(m,i,current)^
}
fn project_vertices(m) map^ {
    let near=neighbours(edges(m)^)^
    let points=[for (i,p in m.points) vertex_at_limit(m,i,near[string(i)])^];
    {*:m,points:points}
}
pub fn evaluate(g,t,channels,specs,level,query=null,project=false) map^ {
    let loop=g.subdivision=='loop'
    let valid=if (not contains(['loop','catmull-clark','bilinear'],g.subdivision)^ or not (level is int) or level<1 or level>5 or
        (loop and any([for (f in g.faces) len(f)!=3])) or
        (g.boundary!=null and not contains(['edge','corners'],g.boundary)^))
        raise error("scene: invalid subdivision scheme, boundary or refinement level")
    let holes=if (g.holes==null) [] else g.holes
    let origin=[for (i,f in g.faces where not contains(holes,i)^) i]
    let quota=if (len(origin)==0 or (query==null and len(t.vertices)*(4**level)>1572864)) raise error("scene: empty or oversized subdivision")
    let active=[for (s in specs,let ids=g[s[1]++"Indices"],let domain=g[s[1]++"Domain"]
        where channels[s[0]]!=null and s[0]!="normals")
        {key:s[0],width:s[2],ids:ids,vertex:domain=='vertex' or (domain==null and ids==null)}]
    let layout=[for (i,s in active) {*:s,start:(if (s.vertex) 3 else 0)+sum([for (j,b in active where j<i and b.vertex==s.vertex) b.width])}]
    let points=[for (i,p in g.positions) [*p,*[for (s in layout where s.vertex) *g[s.key][if (s.ids==null) i else s.ids[i]]]]]
    let offsets=[0,*math.cumsum([for (f in g.faces) len(f)])^]
    let attrs=if (all([for (s in layout) s.vertex])) [] else [for (i in origin)
        [for (j,v in g.faces[i]) [for (s in layout,let start=(offsets[i]+j)*s.width where not s.vertex)
            *slice(channels[s.key],start,start+s.width)]]]
    let creases=map([for (e in (if (g.creases==null) [] else g.creases)) (key(e[0],e[1]),e[2])])
    let corners=map([for (c in (if (g.corners==null) [] else g.corners)) (string(c[0]),c[1])])
    var mesh={points:points,faces:[for (i in origin) g.faces[i]],origin:origin,attrs:attrs,creases:creases,corners:corners,
        loop:loop,linear:g.subdivision=='bilinear',boundary:g.boundary,left:g.winding=='left'}
    if (query!=null) {
        let checked=edges(mesh)^
        return surface_at(mesh,query)^
    }
    var i=0
    while (i<level) {
        mesh=refine(mesh)^
        i=i+1
    }
    return finish(if (project) project_vertices(mesh)^ else mesh,layout)^
}
