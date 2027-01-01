// D9.5.6v2: build ordinary Scene3D values. Keep stage paths and layer bindings outside them.
import u: .usd_layer
import writer: .usd_write
import geo: .usd_geometry
import tr: .transform
import colors: lambda.color
import simulation: lambda.physics.usd
import model: .model
import framing: .framing

fn world(stage,o) array^ {
    let parent=if (o.parent=="" or contains(u.seq(o.v.xformOpOrder),"!resetXformStack!")^)
        tr.matrix(geo.zero,if (stage.up=="Z") [0-math.pi/2,0,0] else geo.zero,[1,1,1])^
        else world(stage,stage.objects[o.parent])^;
    tr.multiply(parent,geo.matrix(o,stage.units)^)^
}
fn inherited(stage,o,key) any^ =>
    if (o.v[key]!=null or o.parent=="") o.v[key] else inherited(stage,stage.objects[o.parent],key)^
fn visible(stage,o) bool^ => o.v.visibility!="invisible" and (o.parent=="" or visible(stage,stage.objects[o.parent])^)
fn color(v) string^ => colors.hex([for (x in v) colors.srgb_from_linear(x)^])
fn linked(stage,ref) any^ => if (ref==null) null else stage.objects[split(u.seq(ref)[0],".")^[0]]
fn texture(stage,shader) array^ {
    let image_field=shader.bindings["inputs:file"]
    if (image_field==null) [] else {
        let key=u.resolve(image_field.key,image_field.value)^
        let bytes=stage.document.assets[key]
        let valid=if (stage.document.packaged==true and bytes==null) raise error("USD: missing package texture "++key)
        let encoded=if (bytes!=null) format(bytes,'json')^
        let src=if (bytes==null) key else "data:image/"++(if (ends_with(key,".png")) "png" else "jpeg")++
            ";base64,"++slice(encoded,1,len(encoded)-1)^;
        [<texture src:src>]
    }
}
fn material(stage,o) element^ {
    let mat=linked(stage,inherited(stage,o,"material:binding")^)^
    let shader=linked(stage,mat.v["outputs:surface.connect"])^
    let unsupported=if (mat!=null and shader.v["info:id"]!="UsdPreviewSurface" and stage.options.preview!=true)
        raise error("USD: unsupported surface at "++mat.path)
    let v=shader.v
    let images=texture(stage,linked(stage,v["inputs:diffuseColor.connect"])^)^
    let base=u.fallback(v["inputs:diffuseColor"],[1,1,1]);
    <material type:'standard',color:color(base)^,metalness:u.fallback(v["inputs:metallic"],0),
        roughness:u.fallback(v["inputs:roughness"],0.5),opacity:u.fallback(v["inputs:opacity"],1),
        side:if (o.v.doubleSided==true) 'double' else 'front',*images>
}
fn lens(stage,o,m,id) element^ {
    let v=o.v, p=tr.point(m,geo.zero)^
    let clip=u.fallback(v.clippingRange,[1,1000000])*stage.units
    let h=u.fallback(v.verticalAperture,15.2908),w=u.fallback(v.horizontalAperture,20.955)
    let focal=u.fallback(v.focalLength,50);
    <camera id:id,name:o.name,type:if (v.projection=="orthographic") 'orthographic' else 'perspective',
        fov:360*math.atan(h/(2*focal))/math.pi,aspect:w/h,view_height:h*stage.units/10,
        near:clip[0],far:clip[1],position:p,target:tr.point(m,[0,0,-1])^,up:tr.point(m,[0,1,0])^-p>
}
fn light(o,m,id) element^ {
    let v=o.v
    let kind=if (o.schema=="DistantLight") 'directional' else if (o.schema=="DomeLight") 'ambient' else 'point';
    <light id:id,type:kind,position:tr.point(m,geo.zero)^,target:tr.point(m,[0,0,-1])^,
        color:color(u.fallback(v["inputs:color"],[1,1,1]))^,
        intensity:u.fallback(v["inputs:intensity"],1)*(2**u.fallback(v["inputs:exposure"],0))>
}
let geometry_types=["Mesh","NurbsPatch","NurbsCurves","Cube","Sphere","Capsule","Cylinder","Cone"]
fn draw_node(stage,o,pose,body,options) array^ {
    let id=stage.ids[o.path], kind=o.schema,v=o.v
    // A positive box scale belongs in the full extents of both shapes. Physics
    // only receives the rigid transform and uses metres for its joint anchors.
    let transform=geo.pose(pose)^
    let bake=kind=="Cube" and body!=null and transform.scale!=null
    let data=map([for (k,rule in options.fields,let b=o.bindings[rule[0]],
        let valid=if (b!=null and b.field.dtype!=rule[1]) raise error("USD: incompatible declaration on "++o.path++"."++rule[0])
        where b.value!=null) (string(k),b.value)])
    let attrs={id:id,name:o.name,*:if (len(data)==0) {} else {data:data},*:if (bake) {position:transform.position,quaternion:transform.quaternion} else transform,visible:visible(stage,o)^,
        *:if (body==null) {} else {physics:body}}
    if (kind=="Camera") [lens(stage,o,pose,id)^]
    else if (contains(["DistantLight","SphereLight","DomeLight"],kind)^) [light(o,pose,id)^]
    else if (contains(geometry_types,kind)^) {
        let original=geo.geometry(o,stage.units)^
        let g=if (bake) <geometry type:'box',size:original.size*transform.scale> else original
        let mat=material(stage,o)^;
        if (kind=="NurbsCurves") [<'line-segments' *:attrs,g; <material type:'basic',color:mat.color>>]
        else if (kind=="Mesh") [<mesh *:attrs,*:map([for (k,x in g where string(k)^!="type") (string(k),x)]),mat>]
        else [<mesh *:attrs,g; mat>]
    } else if (body!=null or kind=="Xform" or kind=="Scope" or kind==null) [<group *:attrs>]
    else if (contains(["Material","Shader","NodeGraph","PhysicsScene"],kind)^ or ends_with(kind,"Joint")^) []
    else if (options.preview==true) [] else raise error("USD: unsupported projection at "++o.path++" ("++kind++")")
}
// One batch per prototype keeps instance selection independent of resource identity.
fn batches(stage,o,pose) array^ {
    let v=o.v
    let refs=u.seq(v.prototypes), indexes=v.protoIndices
    let hidden=u.seq(v.invisibleIds)
    let valid=if (len(indexes)!=len(v.positions) or not all([for (i in indexes) i>=0 and i<len(refs)]) or
        any([for (a in [v.scales,v.orientations,v.ids] where a!=null) len(a)!=len(indexes)]))
        raise error("USD: inconsistent instance arrays at "++o.path);
    [for (j,ref in refs,let proto=stage.objects[ref],
        let ok=if (proto==null or not contains(geometry_types,proto.schema)^) raise error("USD: unsupported prototype "++ref),
        let base=geo.matrix(proto,stage.units)^,
        let ids=[for (i,index in indexes where index==j and not contains(hidden,u.fallback(v.ids[i],i))^) i]
        where len(ids)>0)
        *[for (part in 0 to ((len(ids)-1) div model.INSTANCE_LIMIT),
            let selected=slice(ids,part*model.INSTANCE_LIMIT,min([len(ids),(part+1)*model.INSTANCE_LIMIT])))
        (let transforms=[for (i in selected,let local=tr.compose(v.positions[i]*stage.units,geo.quaternion(v.orientations[i]),u.fallback(v.scales[i],[1,1,1])))
            tr.multiply(local,base)^],
         let g=geo.geometry(proto,stage.units)^,let m=material(stage,proto)^,
         let id=stage.ids[o.path]++"-batch-"++string(j)++"-"++string(part),
         {node:<mesh id:id,instances:transforms,*:geo.pose(pose)^,visible:visible(stage,o)^,g; m>,
            selection:{path:o.path,prototype:ref,indices:selected,ids:[for (i in selected) u.fallback(v.ids[i],i)]}})]]
}
fn subset_meshes(stage,o,pose,subsets,options) array^ {
    let g=geo.geometry(o,stage.units)^
    let used=[for (s in subsets) *s.v.indices]
    let valid=if (len(unique(used))!=len(used) or any([for (x in used) x<0 or x>=len(g.faces)]))
        raise error("USD: overlapping or invalid material subset at "++o.path);
    [for (i,s in [o,*subsets],
        let holes=unique([*u.seq(g.holes),*if (i==0) used else
           [for (j,f in g.faces where not contains(s.v.indices,j)^) j]])
        where len(holes)<len(g.faces)^)
        (let group=<geometry *:g,holes:holes>,let m=material(stage,s)^,
            <mesh id:stage.ids[s.path],*:geo.pose(pose)^,visible:visible(stage,o)^,group; m>)]
}
pub fn project(stage,options={}) map^ {
    let config={*:options,fields:writer.profile(options.fields)^}
    let poses=map([for (o in stage.items) (o.path,world(stage,o)^)])
    let sim=if (options.physics==true) simulation.project(stage,poses)^ else {nodes:[],bodies:{}}
    let prototypes=[for (o in stage.items where o.schema=="PointInstancer") *u.seq(o.v.prototypes)]
    let subsets=[for (o in stage.items where o.schema=="GeomSubset" and o.v.familyName=="materialBind") o]
    let selected=[for (o in stage.items,
        let purpose=inherited(stage,o,"purpose")^
        where not contains(prototypes,o.path)^ and o.schema!="GeomSubset" and
            (purpose==null or contains(u.fallback(options.purposes,["default","render"]),purpose)^)) o]
    let groups=map([for (o in selected where o.schema=="PointInstancer") (o.path,batches(stage,o,poses[o.path])^)])
    let objects=[for (o in selected,let faces=[for (s in subsets where s.parent==o.path) s])
        *if (o.schema=="PointInstancer") [for (batch in groups[o.path]) batch.node]
        else if (len(faces)>0 and sim.bodies[o.path]==null) subset_meshes(stage,o,poses[o.path],faces,options)^
        else draw_node(stage,o,poses[o.path],sim.bodies[o.path],config)^]
    let cameras=[for (c in objects where name(c)^=='camera') c.id]
    let eye=if (options.camera=='frame') null else if (options.camera!=null) stage.ids[options.camera] else cameras[0]
    let check=if (options.camera!=null and options.camera!='frame' and not contains(cameras,eye)^)
        raise error("USD: selected camera is missing")
    let extra=if (eye!=null) [] else [<camera id:"frame",type:'perspective',position:[0,0,5],target:geo.zero>]
    let editable=<scene camera:u.fallback(eye,"frame"), *extra; *sim.nodes; *objects>
    let prepared=model.prepare(editable,options)^
    let group=<group *[for (c in u.kids(prepared.scene)^ where c.id!="frame") c]>
    let fit=if (eye==null) framing.frame(group)^
    let scene=if (eye!=null) prepared.scene else <scene camera:"frame",
        <camera id:"frame",type:'perspective',fov:50.0,position:fit.position,target:fit.center,
            near:fit.radius*0.001,far:fit.radius*160>; *u.kids(group)>
    let base=map([for (o in stage.items) (stage.ids[o.path],{path:o.path,fields:o.bindings})])
    let instances=map([for (key,batch in groups) for (b in batch) (b.node.id,b.selection)])
    let mappings={*:base,*:instances};
    {scene:scene,editable:editable,group:group,mappings:mappings,geometry:prepared.mappings,
        diagnostics:[for (o in stage.items where options.preview==true and
            not any([for (n in objects) n.id==stage.ids[o.path]])) {path:o.path,reason:"retained in source"}]}
}
