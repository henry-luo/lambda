// D10.1.11v2: a corner always refers back to its authored polygon and vertex.
import tr: .transform

pub fn editable(n) bool => (name(n)=='geometry' and n.type=='polygon') or
    (name(n)=='mesh' and (n.positions!=null or n.faces!=null))

pub fn topology(points,faces) map^ {
    let valid=if (not (points is array and faces is array) or len(points)>262144 or len(faces)==0 or
        not all([for (p in points) tr.vector(p,3)]) or not all([for (f in faces)
            f is array and len(f)>=3 and len(f)<=256 and len(unique(f)^)==len(f) and
            all([for (v in f) v is int and v>=0 and v<len(points)])]))
        raise error("scene: invalid polygon positions or face indices")
    let sizes=[for (f in faces) len(f)]
    let check=if (sum(sizes)>1572864) raise error("scene: polygon corner quota exceeded")
    let starts=[0,*math.cumsum(sizes)^]
    let verts=[for (f in faces) *f]
    let owners=[for (i,f in faces) for (v in f) i]
    let triangles=math.mesh_tessellate([for (p in points) *p],verts,starts)^;
    {vertices:verts,owners:owners,triangles:triangles}
}

fn channel(g,t,key,prefix,width) array^ {
    let values=g[key], ids=g[prefix++"Indices"], domain=g[prefix++"Domain"]
    let mode=if (domain!=null) domain else if (ids!=null) 'corner' else 'vertex'
    let n=if (mode=='corner') len(t.vertices) else if (mode=='face') len(g.faces)
        else if (mode=='vertex') len(g.positions) else if (mode=='mesh') 1 else 0
    let valid=if (n==0 or not (values is array) or not all([for (v in values) tr.vector(v,width)]) or
        (if (ids==null) len(values)!=n else not (ids is array) or len(ids)!=n or
            not all([for (i in ids) i is int and i>=0 and i<len(values)])))
        raise error("scene: invalid polygon channel "++key);
    [for (i,v in t.vertices,let k=if (mode=='vertex') v else if (mode=='corner') i else if (mode=='face') t.owners[i] else 0)
        *values[if (ids==null) k else ids[k]]]
}

pub fn prepare(g,options={}) map^ {
    let conflict=if (g.geometry!=null or any([for (c in content(g)^ where name(c)^=='geometry') true]))
        raise error("scene: conflicting inline polygon and geometry")
    let supported=if (g.subdivision!=null and g.subdivision!='none' and options.cage!=true)
        raise error("scene: subdivision requires an explicit cage preview")
    let t=topology(g.positions,g.faces)^
    let holes=if (g.holes==null) [] else g.holes
    let channels=map([for (s in [["uvs","uv",2],["uvs1","uv1",2],["normals","normal",3],["colors","color",3]]
        where g[s[0]]!=null or g[s[1]++"Indices"]!=null) (s[0],channel(g,t,s[0],s[1],s[2])^) ])
    let order=if (g.winding=='left') [0,2,1] else [0,1,2]
    let ids=[for (i in 0 to (len(t.triangles)^ div 3 - 1)
        where not contains(holes,t.owners[t.triangles[3*i]])^) for (j in order) t.triangles[3*i+j]]
    let geom=<geometry type:'buffer', *:(if (name(g)=='geometry' and g.id!=null) {id:g.id} else {}),
        positions:[for (v in t.vertices) *g.positions[v]],indices:ids,*:channels>
    let attrs=map([for (k,v in g where (k is string or k is symbol) and
        contains(["name","id","data","instances","position","scale","rotation","matrix","quaternion","visible","physics","material","cast-shadow","receive-shadow"],string(k))^) (string(k),v)])
    let children=[for (c in content(g)^) if (name(c)^=='material' and g.side!=null) <material *:c,side:g.side> else c]
    let material=if (g.material!=null or any([for (c in children) name(c)^=='material'])) []
        else [<material type:'standard',color:"#ffffff",side:if (g.side==null) 'front' else g.side>]
    let node=if (name(g)=='geometry') geom else <mesh *:attrs, geom; *children; *material>;
    {node:node, geometry:geom, vertices:t.vertices,corners:ids,faces:[for (i in 0 to (len(ids) div 3 - 1)) t.owners[ids[i*3]]]}
}
