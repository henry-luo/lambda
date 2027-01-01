// D10.1.11v2: canonical authoring bindings. Existing declarations win on source edits.
import u: .usd_layer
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
    if (dtype=="rel") "<"++v++">"
    else if (ends_with(dtype,"[]")^) "["++join([for (x in v) literal(x)^],", ")^++"]"
    else literal(v)^
}
pub fn field(f) string^ => f[0]++" "++f[1]++" = "++typed(f[0],f[2])^++u.fallback(f[3],"")++"\n"
fn triples(a,n) array^ {
    let valid=if (len(a)%n!=0) raise error("USD: incomplete buffer tuple");
    [for (i in 0 to ((len(a) div n)-1)) slice(a,i*n,i*n+n)]
}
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
    if (v<=0.04045) v/12.92 else ((v+0.055)/1.055)**2.4]
fn surface(m,path,ctx) string^ {
    let tex=if (m.texture!=null) ctx.resources[m.texture] else [for (x in u.kids(m) where name(x)^=='texture') x][0]
    let valid=if ((m.texture!=null and tex==null) or (tex!=null and (tex.src==null or starts_with(tex.src,"data:")^)))
        raise error("USD: export requires a named texture asset at "++path)
    let sample=if (tex==null) "" else
        "def Shader \"UV\" {\nuniform token info:id = \"UsdPrimvarReader_float2\"\nstring inputs:varname = \"st\"\nfloat2 outputs:result\n}\n"++
        "def Shader \"Albedo\" {\nuniform token info:id = \"UsdUVTexture\"\nasset inputs:file = "++asset_ref(tex.src)^++
        "\nfloat2 inputs:st.connect = <"++path++"/Surface/UV.outputs:result>\nfloat3 outputs:rgb\n}\n"
    let connect=if (tex==null) "" else "color3f inputs:diffuseColor.connect = <"++path++"/Surface/Albedo.outputs:rgb>\n"
    let fields=[["uniform token","info:id","UsdPreviewSurface"],["color3f","inputs:diffuseColor",linear(u.fallback(m.color,"#ffffff"))^],
        ["float","inputs:metallic",u.fallback(m.metalness,0)],["float","inputs:roughness",u.fallback(m.roughness,0.5)],
        ["float","inputs:opacity",u.fallback(m.opacity,1)]];
    "def Material \"Surface\" {\ntoken outputs:surface.connect = <"++path++"/Surface/Preview.outputs:surface>\n"++
        "def Shader \"Preview\" {\n"++join([for (f in fields) field(f)^],"")^++connect++"token outputs:surface\n}\n"++sample++"}\n"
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
        let apis=[*ph.apis,*if (m==null and contact=="") [] else ["MaterialBindingAPI"]]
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
    let roots=if (u.tag(scene)=='scene' and len(nodes)>1 and scene.root==null) [<group name:"World",*nodes>] else nodes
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
fn flattened_field(stage,b) string^ {
    let p=b.field
    let target=p.dtype=="rel" or ends_with(p.key,".connect")^
    let raw=slice(stage.document.layers[b.key].source,p.begin,p.end)
    let text=if (not target or b.value==null) raw else if (b.value is array)
        "["++join([for (v in b.value) typed("rel",v)^],", ")^++"]" else typed("rel",b.value)^
    let meta=[for (key,m in b.metadata,let f=m.field where f.begin!=null)
        f.key++" = "++slice(stage.document.layers[m.key].source,f.begin,f.end)];
    (if (p.custom==null) "" else "custom ")++(if (p.variability==null) "" else p.variability++" ")++
        p.dtype++" "++p.key++" = "++text++(if (len(meta)==0) "" else " ("++join(meta,"; ")^++")")++"\n"
}
fn flat_children(stage,parent) string^ {
    let blocks=[for (o in stage.items where o.parent==parent)
        (let api=if (len(o.apis)==0) "" else " (apiSchemas = "++typed("token[]",o.apis)^++")",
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
