// D10.1.11v2: canonical authoring bindings. Existing declarations win on source edits.
import u: .usd_layer
import paths: lambda.io.path
import shade: .usd_shade
import graph: .graph
import geo: .usd_geometry
import poly: .polygon
import nurbs: .nurbs
import camera: .camera
import colors: lambda.color
import physics: lambda.physics.usd

pub fn quote(x) string^ => format(string(x),'json')^
fn identifier(x) string^ {
    let s=string(x)
    let valid=if (len(s)==0 or contains("0123456789",s[0])^ or
        not all([for (i in 0 to (len(s)-1)) contains("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_",s[i])^]))
        raise error("USD: invalid object identifier "++s);
    s
}
// Application aliases are explicit and namespaced so they cannot shadow built-in fields.
pub fn profile(fields) map^ {
    let pairs=[for (local,entry in u.fallback(fields,{}),
        let parts=split(entry[0],":")^,
        let valid=if (len(parts)<2 or len(entry)!=2 or contains(["physics","primvars","xformOp","material","inputs","outputs"],parts[0])^)
            raise error("USD: expected a custom namespace for "++string(local)),
        let key=join([for (part in parts) identifier(part)^],":")^,
        let array_type=ends_with(entry[1],"[]")^,
        let base=identifier(if (array_type) slice(entry[1],0,len(entry[1])-2)^ else entry[1])^)
        (string(local),[key,base++(if (array_type) "[]" else "")])]
    let table=map(pairs)
    let valid=if (len(unique([for (key,x in table) x[0]]))!=len(table)) raise error("USD: ambiguous custom binding");
    table
}
pub fn custom(fields,data) array^ =>
    [for (local,value in u.fallback(data,{}),let rule=fields[local],
        let valid=if (rule==null) raise error("USD: missing binding for data."++string(local)))
        ["custom "++rule[1],rule[0],value]]
pub fn literal(v) string^ {
    if (v is array) "("++join([for (x in v) literal(x)^],", ")^++")"
    else if (v is symbol or v is string) quote(v)^
    else if (v is bool or v is number) format(v,'json')^
    else raise error("USD: missing or unsupported value")
}
pub fn typed(dtype,v) string^ {
    if (dtype=="asset") asset_ref(v)^
    else if (dtype=="rel") "<"++v++">"
    else if (ends_with(dtype,"[]")^) "["++join([for (x in v) literal(x)^],", ")^++"]"
    else literal(v)^
}
pub fn field(f) string^ => f[0]++" "++f[1]++" = "++typed(f[0],f[2])^++u.fallback(f[3],"")++"\n"
fn triples(a,n) array^ {
    let valid=if (len(a)%n!=0) raise error("USD: incomplete buffer tuple");
    [for (i in 0 to ((len(a) div n)-1)) slice(a,i*n,i*n+n)]
}
// A crease edit must replace lengths, indices and weights together.
pub fn sharpness(g) array^ => [
        *if (g.boundary==null) [] else [["uniform token","interpolateBoundary",if (g.boundary=='edge') "edgeOnly"
            else if (g.boundary=='corners') "edgeAndCorner" else "none"]],
        *if (g.creases==null) [] else [["int[]","creaseLengths",[for (e in g.creases) 2]],
            ["int[]","creaseIndices",[for (e in g.creases) *[e[0],e[1]]]],["float[]","creaseSharpnesses",[for (e in g.creases) e[2]]]],
        *if (g.corners==null) [] else [["int[]","cornerIndices",[for (c in g.corners) c[0]]],
            ["float[]","cornerSharpnesses",[for (c in g.corners) c[1]]]]]
fn mesh_fields(g) array^ {
    let flat=g.type=='buffer'
    let rows=if (flat) triples(g.positions,3)^ else g.positions
    let faces=if (flat) triples(if (g.indices!=null) g.indices else [for (i in 0 to (len(rows)^-1)) i],3)^ else g.faces
    let checked=if (not flat) poly.prepare(g,{cage:true})^ else poly.topology(rows,faces)^
    let scheme=if (g.subdivision=='catmull-clark') "catmullClark" else u.fallback(g.subdivision,"none")
    let interp={mesh:"constant",corner:"faceVarying",face:"uniform",vertex:"vertex"}
    let streams=[for (c in geo.channels where g[c[0]]!=null)
        *(let ids=g[c[1]++"Indices"],let key=if (c[0]=="normals" and ids!=null) "primvars:normals" else c[2],
        let values=if (flat) triples(g[c[0]],if (c[1]=="uv" or c[1]=="uv1") 2 else 3)^ else g[c[0]],
        let mode=u.fallback(g[c[1]++"Domain"],if (ids==null) 'vertex' else 'corner'),
        [[c[3],key,values," (interpolation = "++quote(interp[string(mode)])^++")"],
            *if (ids==null) [] else [["int[]",key++":indices",ids]]])];
    [["point3f[]","points",rows],["int[]","faceVertexCounts",[for (face in faces) len(face)]],
        ["int[]","faceVertexIndices",[for (face in faces) *face]],["uniform token","subdivisionScheme",scheme],
        *sharpness(g)^,
        *if (g.holes==null) [] else [["int[]","holeIndices",g.holes]],
        *if (g.winding=='left') [["uniform token","orientation","leftHanded"]] else [],*streams]
}
pub fn transforms(n,more=[]) array^ {
    let pivot=if (n.pivot==null) [] else [["double3","xformOp:translate:pivot",n.pivot]]
    let aim=if (n.target!=null and (u.tag(n)=='camera' or u.tag(n)=='light'))
        camera.prepare({position:n.position,target:n.target,up:n.up})^
    let q=n.quaternion
    let ops=if (aim!=null) [["matrix4d","xformOp:transform",
        [[*aim.right,0],[*aim.vertical,0],[*aim.back,0],[*aim.position,1]]]]
        else if (n.matrix!=null) [["matrix4d","xformOp:transform",triples(n.matrix,4)^]]
        else [*if (n.position==null) [] else [["double3","xformOp:translate",n.position]],
            *pivot,*if (n.rotation==null) [] else [["float3","xformOp:rotateZYX",n.rotation*(180/math.pi)]],
            *if (q==null) [] else [["quatf","xformOp:orient",[q[3],q[0],q[1],q[2]]]],
            *if (n.scale==null) [] else [["float3","xformOp:scale",n.scale]],*more]
    let order=[*[for (op in ops) op[1]],*if (n.pivot==null) [] else ["!invert!xformOp:translate:pivot"]];
    if (len(ops)==0) [] else [*ops,["uniform token[]","xformOpOrder",order]]
}
fn linear(text) array^ => [for (v in slice(colors.parse(text)^,0,3))
    colors.linear_from_srgb(v)^]
fn mapping(tex) array^ {
    let t=u.fallback(tex["uv-transform"],[1,0,0,0,1,0])
    let sx=sqrt(t[0]*t[0]+t[3]*t[3])
    let angle=if (sx>0) math.atan2(t[3],t[0]) else math.atan2(0-t[1],t[4])
    let sy=t[4]*cos(angle)-t[1]*sin(angle)
    let check=if (len(t)!=6 or abs(t[1]*cos(angle)+t[4]*sin(angle))>0.000001)
        raise error("USD: UV shear requires a multi-node transform");
    [["float2","inputs:scale",[sx,sy]],["float","inputs:rotation",angle*180/math.pi],
        ["float2","inputs:translation",[t[2],t[5]]]]
}
fn sampler(value) string^ {
    let result=[for (k,v in shade.wrap where v==value) string(k)][0];
    if (result==null) raise error("USD: unsupported texture sampler") else result
}
fn parameter_text(values) string^ => join([for (f in values) field(f)^],"")^
fn sample_graph(m,tex,path,id,slot,ports) string^ {
    let valid=if (tex==null or tex.src==null or starts_with(tex.src,"data:")^)
        raise error("USD: export requires a named texture asset at "++path)
    let ref=path++"/Surface/"++id
    let attr=if (tex["uv-set"]==1) "st1" else "st"
    let uv="def Shader "++quote(id++"UV")^++" {\nuniform token info:id = \"UsdPrimvarReader_float2\"\nstring inputs:varname = "++
        quote(attr)^++"\nfloat2 outputs:result\n}\n"
    let transform=if (tex["uv-transform"]==null) "" else
        "def Shader "++quote(id++"Map")^++" {\nuniform token info:id = \"UsdTransform2d\"\nfloat2 inputs:in.connect = <"++
            ref++"UV.outputs:result>\n"++parameter_text(mapping(tex)^)^++"float2 outputs:result\n}\n"
    let base=linear(u.fallback(m.color,"#ffffff"))^
    let strength=u.fallback(m["occlusion-strength"],1)
    let normal=2*u.fallback(m["normal-scale"],1)
    let scale=if (slot=="normal-texture") [normal,normal,2,1] else if (slot=="texture") [*base,u.fallback(m.opacity,1)]
        else if (slot=="occlusion-texture") [strength,1,1,1]
        else if (slot=="metal-rough-texture") [1,u.fallback(m.roughness,1),u.fallback(m.metalness,1),1]
        else if (slot=="emissive-texture") [*(linear(u.fallback(m.emissive,"#ffffff"))^*u.fallback(m["emissive-intensity"],1)),1]
        else if (slot=="clearcoat-texture") [u.fallback(m.clearcoat,1),1,1,1]
        else if (slot=="clearcoat-roughness-texture") [1,u.fallback(m["clearcoat-roughness"],1),1,1] else [1,1,1,1]
    let fields=[["float4","inputs:scale",scale],
        *if (slot=="normal-texture") [["float4","inputs:bias",[0-normal/2,0-normal/2,-1,0]]]
         else if (slot=="occlusion-texture") [["float4","inputs:bias",[1-strength,0,0,0]]] else [],
        *if (tex["color-space"]==null and (slot=="texture" or slot=="emissive-texture")) [] else
            [["token","inputs:sourceColorSpace",if (tex["color-space"]=='srgb') "sRGB" else "raw"]],
        *[for (i,k in ["wrap-s","wrap-t"]) ["token",if (i==0) "inputs:wrapS" else "inputs:wrapT",sampler(u.fallback(tex[k],10497))^]]]
    let outputs=join([for (rule in ports) (if (rule[2]=="rgb") "float3" else "float")++" outputs:"++rule[2]++"\n"],"")^;
    uv++transform++"def Shader "++quote(id)^++" {\nuniform token info:id = \"UsdUVTexture\"\nasset inputs:file = "++asset_ref(tex.src)^++
        "\nfloat2 inputs:st.connect = <"++ref++(if (transform=="") "UV" else "Map")++".outputs:result>\n"++
        parameter_text(fields)^++outputs++"}\n"
}
fn surface(material,path,ctx) string^ {
    let m=if (material.type=='graph') graph.lower(material,graph.asset_name(material)^)^
        else if (material.type=='shader') raise error("USD: executable shader materials are disabled")
        else material
    let inline_tex=[for (x in u.kids(m)^ where name(x)^=='texture') x][0]
    let fields=[["uniform token","info:id","UsdPreviewSurface"],["color3f","inputs:diffuseColor",linear(u.fallback(m.color,"#ffffff"))^],
        ["float","inputs:metallic",u.fallback(m.metalness,0)],["float","inputs:roughness",u.fallback(m.roughness,0.5)],
        ["float","inputs:opacity",u.fallback(m.opacity,1)],
        *if (m["alpha-mode"]=='mask') [["float","inputs:opacityThreshold",u.fallback(m["alpha-cutoff"],0.5)]] else [],
        *if (m.emissive==null) [] else [["color3f","inputs:emissiveColor",linear(m.emissive)^*u.fallback(m["emissive-intensity"],1)]],
        *if (m.type!='physical') [] else [["float","inputs:ior",u.fallback(m.ior,1.5)],
            ["float","inputs:clearcoat",u.fallback(m.clearcoat,0)],["float","inputs:clearcoatRoughness",u.fallback(m["clearcoat-roughness"],0.01)]]]
    let slots=[*shade.slots,*if (m["alpha-mode"]=='mask' or m["alpha-mode"]=='blend') [["texture","opacity","a","float"]] else []]
    let maps=[for (r in slots where m[r[0]]!=null or (r[0]=="texture" and inline_tex!=null) group by r[0] as slot into ports)
        (let tex=if (m[slot]!=null) ctx.resources[m[slot]] else inline_tex,
         let id="Map_"++replace(slot,"-","_"),
         {source:sample_graph(m,tex,path,id,slot,ports)^,links:join([for (rule in ports)
            rule[3]++" inputs:"++rule[1]++".connect = <"++path++"/Surface/"++id++".outputs:"++rule[2]++">\n"],"")^})];
    "def Material \"Surface\" {\ntoken outputs:surface.connect = <"++path++"/Surface/Preview.outputs:surface>\n"++
        "def Shader \"Preview\" {\n"++parameter_text(fields)^++join([for (b in maps) b.links],"")^++"token outputs:surface\n}\n"++
        join([for (b in maps) b.source],"")^++"}\n"
}
fn info(n,g) any^ {
    let k=u.tag(n)
    if (k=='camera') {
        let f=u.fallback(n.focalLength,50)/100
        let h=if (n.type=='orthographic') u.fallback(n.view_height,3.5)*10 else 2*f*math.tan(u.fallback(n.fov,45)*math.pi/360);
        ["Camera",[["float","focalLength",f],["float","verticalAperture",h],
            ["float","horizontalAperture",h*u.fallback(n.aspect,1.0)],
            ["token","projection",u.fallback(n.type,'perspective')],["float2","clippingRange",[u.fallback(n.near,0.1),u.fallback(n.far,1000)]]]]
    }
    else if (k=='light') [if (n.type=='directional') "DistantLight" else if (n.type=='ambient') "DomeLight" else "SphereLight",
        [["float","inputs:intensity",u.fallback(n.intensity,1)],["color3f","inputs:color",linear(u.fallback(n.color,"#ffffff"))^]]]
    else if (k=='physics') ["PhysicsScene",physics.gravity_fields(n)^]
    else if (k=='joint') [physics.joint_schema(n.type)^,[]]
    else if (g.type=='box' or g.shape=='box') ["Cube",[["double","size",g.size[0]]]]
    else if (g.shape=='sphere') ["Sphere",[["double","radius",g.radius]]]
    else if (g.shape=='capsule') ["Capsule",[["double","radius",g.radius],["double","height",g.height],["uniform token","axis","Y"]]]
    else if (g!=null) ["Mesh",mesh_fields(g)^]
    else if (k=='group' or k=='rigid-body') ["Xform",[]]
    else raise error("USD: unsupported object "++string(k))
}
fn object_name(n,i) string^ => identifier(if (n.name is string) n.name else if (n.id!=null) replace(string(n.id),"-","_")^
    else "Node_"++string(i))^
fn asset_ref(src) string^ {
    let valid=if (contains(src,"@")^ or contains(src,"\n")^) raise error("USD: invalid asset identifier");
    "@"++src++"@"
}
pub fn common(n) array => [*if (n.visible==null) [] else [["token","visibility",if (n.visible) "inherited" else "invisible"]],
    *if (n.side==null) [] else [["uniform bool","doubleSided",n.side=='double']]]
// Sibling overrides must share one enclosing spec for each common path component.
fn branches(entries) string^ {
    let labels=unique([for (e in entries) e.parts[0]]);
    join([for (id in labels,let group=[for (e in entries where e.parts[0]==id) e],
        let bodies=[for (e in group where len(e.parts)^==1) e.body],
        let valid=if (len(bodies)>1) raise error("USD: duplicate override target"),
        let sub=[for (e in group where len(e.parts)^>1) {parts:drop(e.parts,1),body:e.body}])
        "over "++quote(identifier(id)^)^++" {\n"++join(bodies,"")^++
            (if (len(sub)==0) "" else branches(sub)^)++"}\n"],"")^
}
fn branch(path,body) map^ {
    let parts=drop(split(path,"/"),1)
    let valid=if (not starts_with(path,"/")^ or len(parts)==0) raise error("USD: override requires absolute path");
    {parts:parts,body:body}
}
pub fn override_text(path,body) string^ => branches([branch(path,body)^])^
fn instancer(n,i,parent,ctx) string^ {
    let label=object_name(n,i)^,path=parent++"/"++label
    let poses=[for (m in n.instances) geo.pose(m)^]
    let valid=if (len(poses)==0 or n.physics!=null or any([for (p in poses) p.matrix!=null]))
        raise error("USD: instances require rigid poses with scale and no attached bodies")
    let fields=[*transforms(n)^,*common(n),["rel","prototypes",path++"/Prototype"],
        ["int[]","protoIndices",[for (p in poses) 0]],["point3f[]","positions",[for (p in poses) p.position]],
        ["quath[]","orientations",[for (p in poses,let q=p.quaternion) [q[3],q[0],q[1],q[2]]]],
        ["float3[]","scales",[for (p in poses) u.fallback(p.scale,[1,1,1])]]]
    let props=map([for (k,v in n where (k is symbol or k is string) and
        not contains(["name","id","instances","matrix","position","quaternion","rotation","scale","pivot","visible"],string(k)^)) (string(k),v)])
    let proto=<mesh name:"Prototype",*:props,*u.kids(n)>;
    "def PointInstancer "++quote(label)^++" {\n"++join([for (f in fields) field(f)^],"")^++
        object_text(proto,0,path,ctx)^++"}\n"
}
fn object_text(n,i,parent,ctx) string^ {
    let k=u.tag(n)
    if (k=='mesh' and n.instances!=null) instancer(n,i,parent,ctx)^
    else {
        let label=object_name(n,i)^,path=parent++"/"++label
        let children=u.kids(n)
        let c=[for (x in children where name(x)^=='collider') x]
        let b=if (k=='rigid-body') {*:n,colliders:c} else n.physics
        let visual=if (n.positions!=null) n else if (n.geometry!=null) ctx.resources[n.geometry]
            else [for (x in children where name(x)^=='geometry') x][0]
        let compound=if (b!=null) physics.separate(b,visual)^ else false
        let g=if (compound) visual else u.fallback(visual,c[0])
        let m=if (n.material!=null) ctx.resources[n.material] else [for (x in children where name(x)^=='material') x][0]
        let checked=if ((n.material!=null and m==null) or (n.geometry!=null and g==null)) raise error("USD: unresolved resource at "++path)
        let analytic=g!=null and nurbs.analytic(g)
        let shape=if (analytic) [if (g.type=='nurbs-patch') "NurbsPatch" else "NurbsCurves",[]] else info(n,g)^
        let data=if (analytic) nurbs.encode(g,'usda')^ else ""
        let extra=if (shape[0]=="Cube" and (g.size[1]!=g.size[0] or g.size[2]!=g.size[0]))
            [["double3","xformOp:scale:size",g.size/g.size[0]]] else []
        let ph=if (b==null) {apis:[],fields:[]} else physics.declarations(b,compound)^
        let contact=if (ph.material!=null and len(ph.material)>0)
            "def Material \"Contact\" (prepend apiSchemas = [\"PhysicsMaterialAPI\"]) {\n"++
                join([for (f in ph.material) field(f)^],"")^++"}\n" else ""
        let apis=[*ph.apis,*if (n.articulation==true) ["PhysicsArticulationRootAPI"] else [],*if (k=='joint') physics.joint_apis(n)^ else [],*if (m==null and contact=="") [] else ["MaterialBindingAPI"]]
        let meta=[*if (len(apis)==0) [] else ["prepend apiSchemas = "++typed("token[]",apis)^],
            *if (n.src==null) [] else ["prepend references = "++asset_ref(n.src)^]]
        let head="def "++shape[0]++" "++quote(label)^++(if (len(meta)==0) "" else " (\n"++join(meta,"\n")^++"\n)")++" {\n"
        let props=[*shape[1],*custom(ctx.fields,n.data)^,*common(n),*transforms(n,extra)^,*ph.fields,
            *if (k=='joint') physics.joint_fields(n,ctx.targets)^ else [],
            *if (m==null) [] else [["rel","material:binding",path++"/Surface"]],
            *if (contact=="") [] else [["rel","material:binding:physics",path++"/Contact"]],
            *if (m.side=='double' and n.side==null) [["uniform bool","doubleSided",true]] else []]
        let colliders=if (compound) [for (j,x in b.colliders) physics.child(x,j)^] else []
        let nested=[for (j,x in [*children,*colliders] where not contains(['material','geometry','collider'],name(x)^)) object_text(x,j,path,ctx)^];
        head++join([for (f in props) field(f)^],"")^++
            (if (analytic) slice(data,index_of(data,"{")^+1,index_of(data,"}")^)^ else "")++
            (if (m==null) "" else surface(m,path,ctx)^)++contact++join(nested,"")^++"}\n"
    }
}
fn body_paths(nodes,parent) array^ =>
    [for (i,n in nodes where not contains(['geometry','material','collider','override'],u.tag(n))^)
        *(let path=parent++"/"++object_name(n,i)^,let id=u.fallback(n.physics.id,n.id),
          [*if (id==null or (n.physics==null and u.tag(n)!='rigid-body')) [] else [{id:id,path:path}],*body_paths(u.kids(n),path)^])]
pub fn layer(scene,options={}) element^ {
    let children=if (u.tag(scene)=='layer' or u.tag(scene)=='scene') u.kids(scene) else [scene]
    let refs=[for (c in children where name(c)^=='include') asset_ref(c.src)^]
    let nodes=[for (c in children where not contains(['include','resources'],name(c)^)) c]
    // Multiple scene roots need one default reference target. Sparse layers keep their namespaces.
    let roots=if (u.tag(scene)=='scene' and len(nodes)>1 and scene.root==null) [<group name:"World",articulation:scene.articulation,*nodes>] else nodes
    let resources=map([for (c in children where name(c)^=='resources') for (r in u.kids(c)^) (r.id,r)])
    let bindings=body_paths(roots,"")^
    let targets=map([for (b in bindings) (b.id,b.path)])
    let unique_ids=if (len(targets)!=len(bindings)) raise error("USD Physics: ambiguous body ID")
    let ctx={targets:targets,resources:resources,fields:profile(options.fields)^}
    let root=if (scene.root!=null) scene.root else if (len(roots)==1 and u.tag(roots[0])!='override') object_name(roots[0],0)^
    let metadata=[*if (root==null) [] else ["defaultPrim = "++quote(identifier(root)^)^],
        *if (u.tag(scene)=='layer' and scene.units==null and scene.root==null and options.root!=true) [] else ["metersPerUnit = "++literal(if (scene.units=='cm' or (scene.units==null and u.tag(scene)=='layer')) 0.01 else if (scene.units=='mm') 0.001 else 1)^],
        *if (u.tag(scene)=='layer' and scene.up==null and scene.root==null and options.root!=true) [] else ["upAxis = "++quote(if (scene.up=='z') "Z" else "Y")^],
        *if (len(refs)==0) [] else ["subLayers = ["++join(refs,", ")^++"]"]]
    let edits=[for (n in roots where u.tag(n)^=='override')
        branch(n.target,join([for (f in [*common(n),*custom(ctx.fields,n.data)^]) field(f)^],"")^)^]
    let labels=[for (i,n in roots where u.tag(n)^!='override') object_name(n,i)^]
    let valid=if (len(labels)!=len(unique(labels)) or any([for (e in edits) contains(labels,e.parts[0])^]))
        raise error("USD: duplicate root specification")
    let text="#usda 1.0\n"++(if (len(metadata)==0) "" else "(\n"++join(metadata,"\n")^++"\n)\n")++
        join([for (i,n in roots where u.tag(n)^!='override') object_text(n,i,"",ctx)^],"\n")^++branches(edits)^;
    parse(text,'usda')^
}

// A flatten retains composed polygon topology, typed defaults and analytic nets.
// The source text supplies the original precision even for wide integers.
// A flattened layer lives at the root anchor. Resolve from the winning
// declaration first, including individual leaves of a composed dictionary.
fn segments(path) array^ => [for (s in split(path,"/") where s!="" and s!=".") s]
fn rebase(root,key,src) string^ {
    if (src=="" or key==root) asset_ref(src)^ else {
        let base=segments(paths.dirname(paths.normal_path(root)^)^)^
        let target=segments(u.resolve(key,src)^)^
        let mismatch=[for (i,part in base where part!=target[i]) i]
        let n=u.fallback(mismatch[0],len(base));
        asset_ref(join([*[for (s in drop(base,n)^) ".."],*drop(target,n)],"/")^)^
    }
}
fn authored_text(stage,b) string^ {
    let p=b.field
    let source=stage.document.layers[b.key].source;
    if (p.dtype=="asset" and p.value is string) rebase(stage.document.root,b.key,p.value)^
    else if (p.dtype=="asset[]" and p.value is array)
        "["++join([for (src in p.value) rebase(stage.document.root,b.key,src)^],", ")^++"]"
    else slice(source,p.begin,p.end)
}
fn flattened_field(stage,b) string^ {
    let p=b.field
    let target=p.dtype=="rel" or ends_with(p.key,".connect")^
    let raw=authored_text(stage,b)^
    let text=if (not target or u.tag(p.value)=='block') raw else if (b.value==null) "None" else if (b.value is array)
        "["++join([for (v in b.value) typed("rel",v)^],", ")^++"]" else typed("rel",b.value)^
    let meta=[for (key,m in b.metadata,let f=m.field where f.begin!=null)
        f.key++" = "++slice(stage.document.layers[m.key].source,f.begin,f.end)];
    (if (p.custom==null) "" else "custom ")++(if (p.variability==null) "" else p.variability++" ")++
        p.dtype++" "++p.key++" = "++text++(if (len(meta)==0) "" else " ("++join(meta,"; ")^++")")++"\n"
}
fn dictionary_text(stage,entries) string^ {
    let lines=[for (e in entries,let b=e.binding,let f=b.field,
        let value=if (e.children!=null) dictionary_text(stage,e.children)^ else authored_text(stage,b)^)
        f.dtype++" "++quote(e.name)^++" = "++value];
    "{\n"++join(lines,"\n")^++"\n}"
}
fn flat_children(stage,parent) string^ {
    let blocks=[for (o in stage.items where o.parent==parent)
        (let notes=[*if (len(o.apis)==0) [] else ["apiSchemas = "++typed("token[]",o.apis)^],
            *[for (k,d in o.dictionaries) string(k)++" = "++dictionary_text(stage,d.children)^]],
         let api=if (len(notes)==0) "" else " (\n"++join(notes,"\n")^++"\n)",
         let props=join([for (k,b in o.bindings) flattened_field(stage,b)^],"")^,
         let declarations=unique([for (r in o.rows) for (f in u.kids(r.node)^ where name(f)^=='prop' and
            f.begin==null and o.bindings[f.key]==null) f.dtype++" "++f.key++"\n"]),
         "def "++u.fallback(o.schema,"")++" "++quote(o.name)^++api++" {\n"++props++join(declarations,"")^++
            flat_children(stage,o.path)^++"}\n")];
    join(blocks,"")^
}
pub fn flatten(stage) element^ {
    let layer=stage.document.layers[stage.document.root]
    let default_name=u.meta(layer,"defaultPrim")^
    let meta=[*if (default_name==null) [] else ["defaultPrim = "++quote(default_name)^],
        "metersPerUnit = "++literal(stage.units)^,"upAxis = "++quote(stage.up)^,
        *if (u.meta(layer,"kilogramsPerUnit")^==null) [] else ["kilogramsPerUnit = "++literal(stage.mass)^]]
    let text="#usda 1.0\n(\n"++join(meta,"\n")^++"\n)\n"++flat_children(stage,"")^;
    parse(text,'usda')^
}
