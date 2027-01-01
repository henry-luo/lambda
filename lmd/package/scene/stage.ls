// S9.1.2: a stage retains its source snapshots. Every edit returns a new document.
import u: .usd_layer
import writer: .usd_write
import geo: .usd_geometry
import projection: .usd_view
import physics: lambda.physics.usd
import paths: lambda.io.path

pub fn document(source,options={}) map^ {
    if (source is map) u.fallback(source.document,source)
    else if (u.tag(source)=='stage') {
        let layers=map([for (c in u.kids(source)) (c.key,if (name(c)^=='layer') writer.layer(c,{*:options,root:c.key==source.root})^ else c)])
        let check=if (len(layers)!=len(u.kids(source))) raise error("USD: duplicate layer key");
        {root:source.root,layers:layers,assets:{},session:source.session}
    } else if (u.tag(source)=='layer') u.document(writer.layer(source,options)^,options)^
    else u.document(source,options)^
}
pub fn compose(source,options={}) map^ => u.compose(document(source,options)^,options)^
pub fn project(stage,options={}) map^ => projection.project(stage,{*:stage.options,*:options})^

fn binding(o,key) any^ {
    let ch=[for (c in geo.channels where c[0]==key or c[1]++"Indices"==key) c][0]
    if (ch!=null) u.fallback(geo.channel_key(o,ch)^,ch[2])++(if (key==ch[0]) "" else ":indices")
    else if (contains(geo.analytic_keys,key) and (o.schema=="NurbsPatch" or o.schema=="NurbsCurves")) key
    else {*:physics.velocity_keys,visible:"visibility",position:"xformOp:translate",scale:"xformOp:scale",positions:"points",
        side:"doubleSided",subdivision:"subdivisionScheme",focalLength:"focalLength",holes:"holeIndices",
        purpose:"purpose",radius:"radius",height:"height",size:"size"}[key]
}
pub fn explain(stage,path,key) any^ {
    let obj=stage.objects[path]
    let prop=if (starts_with(key,"data.")^) stage.options.fields[slice(key,5)][0] else binding(obj,key)^;
    obj.bindings[prop]
}
fn edit_fields(stage,obj,key,v) array^ {
    let k=binding(obj,key)^
    let f=obj.bindings[k].field
    if (key=="data") writer.custom(writer.profile(stage.options.fields)^,v)^
    else if (key=="visible" or key=="side") writer.common(map([(key,v)]))
    else if (contains(["creases","corners","boundary"],key) and obj.schema=="Mesh") writer.sharpness(map([(key,v)]))^
    else if (key=="faces") [["int[]","faceVertexCounts",[for (face in v) len(face)]],
        ["int[]","faceVertexIndices",[for (face in v) *face]]]
    else if (key=="position" and f==null and obj.v.xformOpOrder==null) writer.transforms({position:v/stage.units})^
    else if (f==null or f.dtype=="rel") raise error("USD: no reversible binding at "++obj.path++"."++key)
    else {
        let val=if (physics.velocity_keys[key]!=null) physics.velocity(stage,key,v)
            else if (contains(["position","radius","height","size"],key)) v/stage.units
            else if (key=="positions" or key=="points") [for (point in v) point/stage.units]
            else if (key=="focalLength") v/(100*stage.units)
            else if (key=="subdivision" and v=='catmull-clark') "catmullClark" else v;
        [[f.dtype,k,val]]
    }
}
fn local_row(obj,key) any^ {
    let candidates=[for (r in obj.rows where r.key==key) r]
    let check=if (len(candidates)>1 or candidates[0].variant!=null) raise error("USD: ambiguous edit at "++obj.path);
    candidates[0]
}
// Reuse the closest existing ancestor. Two sibling edits must not define the parent twice.
fn insert_override(stage,key,path,text,body) string^ {
    let parent=paths.dirname(path)^
    if (parent=="/") text++"\n"++writer.override_text(path,body)^
    else {
        let row=local_row(stage.objects[parent],key)^
        let block=writer.override_text("/"++paths.basename(path)^,body)^;
        if (row==null) insert_override(stage,key,parent,text,block)^
        else slice(text,0,row.node.close)++"\n"++block++slice(text,row.node.close)
    }
}
fn field_type(f) string^ => replace(replace(f[0],"uniform ",""),"custom ","")
fn numeric_value(t,v) any^ {
    if (not (v is number)) raise error("USD: expected a numeric value for "++t)
    else if (t=="float" or ends_with(t,"f")^) f32(v)^
    else if (t=="half" or ends_with(t,"h")^) f16(v)^
    else if (t=="uint64") u64(v)
    else if (t=="int64") i64(v)^
    else if (t=="uint") u32(v)
    else if (t=="uchar") u8(v)
    else if (starts_with(t,"int")^) i32(v)
    else float(v)^
}
fn edit_value(t,v) any^ {
    if (ends_with(t,"[]")^) {
        let check=if (not (v is array)) raise error("USD: expected an array for "++t)
        let base=slice(t,0,len(t)-2);
        [for (x in v) edit_value(base,x)^]
    } else if (t=="token" or t=="string" or t=="asset")
        (if (v is symbol or v is string) string(v) else raise error("USD: expected text"))
    else if (t=="bool") (if (v is bool) v else raise error("USD: expected boolean"))
    else {
        let width=if (starts_with(t,"quat")^) 4 else if (ends_with(t,"64")^) null
            else [for (n in [2,3,4] where contains(t,string(n))^) n][0]
        let matrix=starts_with(t,"matrix")^ or starts_with(t,"frame")^;
        if (width==null) numeric_value(t,v)^
        else if (not (v is array) or len(v)!=width) raise error("USD: incorrect tuple width for "++t)
        else if (matrix) [for (row in v,let check=if (not (row is array) or len(row)!=width)
            raise error("USD: incorrect matrix width")) [for (x in row) numeric_value(t,x)^]]
        else [for (x in v) numeric_value(t,x)^]
    }
}
fn edited_field(p,f) element^ {
    let t=field_type(f)^
    let check=if (p!=null and p.dtype!=t) raise error("USD: declaration mismatch at "++p.key)
        else if (p!=null and p.value==null) raise error("USD: declaration has no editable default at "++p.key)
    let attrs=if (p!=null) map(p) else {key:f[1],dtype:t,
        *:if (starts_with(f[0],"custom ")^) {custom:"custom"} else {},
        *:if (starts_with(f[0],"uniform ")^) {variability:"uniform"} else {}}
    let updated={*:attrs,value:edit_value(t,f[2])^};
    <prop *:updated,*u.kids(p)>
}
// Copy the ancestor chain and edited defaults only. Source paths can differ
// from displayed paths when a prim is mounted through a reference.
fn edit_children(node,parts,fields) array^ {
    let kids=u.kids(node)
    if (len(parts)==0) {
        let edits=map([for (f in fields) (f[1],f)])
        let existing=[for (c in kids where u.tag(c)^=='prop') c.key];
        [*[for (c in kids) if (u.tag(c)^=='prop' and edits[c.key]!=null) edited_field(c,edits[c.key])^ else c],
         *[for (f in fields where not contains(existing,f[1])^) edited_field(null,f)^]]
    } else {
        let child=[for (c in kids where u.tag(c)^=='spec' and c.name==parts[0]) c][0]
        let attrs=if (child==null) {kind:"over",name:parts[0]} else map(child)
        let replacement=<spec *:attrs,*edit_children(child,drop(parts,1),fields)^>;
        if (child==null) [*kids,replacement]
        else [for (c in kids) if (u.tag(c)^=='spec' and c.name==parts[0]) replacement else c]
    }
}
fn edit_layer(layer,row,fields,path) element^ {
    let parts=drop(split(u.fallback(row.source,path),"/"),1)^
    let attrs=if (layer==null) {} else map(layer);
    <usdLayer *:attrs,*edit_children(layer,parts,fields)^>
}
fn replace_fields(stage,key,source,row,fields,path) string^ {
    let matches=[for (f in fields,let p=[for (c in u.kids(row.node)^ where name(c)^=='prop' and c.key==f[1]) c][0])
        {p:p,f:f}]
    let extra=join([for (m in matches where m.p==null) writer.field(m.f)^],"")^
    let text=if (extra=="") source else if (row==null) insert_override(stage,key,path,source,extra)^
        else slice(source,0,row.node.close)++"\n"++extra++slice(source,row.node.close)
    // Replace from right to left so every offset still denotes the original value.
    let chunks=[for (m in matches where m.p!=null order by m.p.begin desc) m]
    var result=text
    var i=0
    while (i<len(chunks)) {
        let m=chunks[i],p=m.p
        let check=if (p.dtype!=field_type(m.f)^) raise error("USD: declaration mismatch at "++path++"."++p.key)
            else if (p.begin==null) raise error("USD: declaration has no editable default at "++path)
        result=slice(result,0,p.begin)++writer.typed(p.dtype,m.f[2])^++slice(result,p.end)
        i=i+1
    }
    return result
}
fn proxy(stage,obj) bool^ => if (obj.parent=="") false else
    (let p=stage.objects[obj.parent], [for (r in p.rows where u.meta(r.node,"instanceable")^!=null) u.meta(r.node,"instanceable")^][0]==true or proxy(stage,p)^)
pub fn change_fields(source,target,path,change) map^ {
    let stage=if (source.items!=null) source else compose(source)^
    let doc=stage.document
    let key=if (target!=null) target else if (doc.session!=null) doc.session else u.resolve(doc.root,"session.usda")^
    let obj=stage.objects[path]
    let valid=if (obj==null or (target!=null and doc.layers[key]==null)) raise error("USD: missing edit target "++path)
    let permitted=if (proxy(stage,obj)^) raise error("USD: cannot edit an instance proxy at "++path)
        else if (target==null and doc.session==null and doc.layers[key]!=null) raise error("USD: session key already in use")
    let fields=[for (k,v in change) *edit_fields(stage,obj,string(k),v)^]
    let distinct=if (len(unique([for (f in fields) f[1]]))!=len(fields)) raise error("USD: conflicting field edits")
    let row=local_row(obj,key)^
    let check=if (row==null and key!=doc.root and key!=doc.session and target!=null)
        raise error("USD: edit requires an unambiguous source or a local override")
    let original=doc.layers[key]
    let layer=if (original.source==null) edit_layer(original,row,fields,path)^
        else parse(replace_fields(stage,key,original.source,row,fields,path)^,'usda')^;
    {*:doc,layers:{*:doc.layers,*:map([(key,layer)])},*:if (target==null) {session:key} else {}}
}
pub fn flatten(stage,options={}) element^ {
    let valid=if (stage.options.payloads==false) raise error("USD: load payloads before flattening")
    writer.flatten(stage)^
}
