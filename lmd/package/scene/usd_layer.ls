// D10.1.11v2 / S9.1.2: acquisition is separate from composition over immutable layers.
import paths: lambda.io.path

pub fn kids(n) array => if (n is element) content(n) ^ { [] } else []
pub fn tag(n) => if (n is element) name(n) ^ { null } else null
pub fn seq(x) array => if (x==null) [] else if (x is array) x else [x]
pub fn fallback(x,d) => if (x==null) d else x
pub fn meta(n,key) any^ => [for (f in kids(n) where tag(f)^=='meta' and f.key==key) f.value][0]
pub fn resolve(key,src) string^ {
    let check=if (not (src is string) or src=="" or contains(src,":")^ or starts_with(src,"/")^ or contains(src,"\\")^)
        raise error("USD: expected a relative dependency in "++key)
    let result=paths.resolve_path(paths.dirname(key)^,src)^;
    result
}
pub fn deps(n,payloads=true) array^ =>
    [for (c in kids(n)) *if (tag(c)=='meta' and (c.key=="subLayers" or c.key=="references" or
        (payloads and c.key=="payload"))) [for (a in seq(c.value)^ where a.src!=null) a.src]
        else if (tag(c)=='spec' or tag(c)=='variant') deps(c,payloads)^ else []]

pub fn resources(n) array^ =>
    [for (c in kids(n)) *if (tag(c)=='prop' and (c.dtype=="asset" or c.dtype=="asset[]"))
        [for (src in seq(c.value)^ where src is string and src!="") src]
        else if (tag(c)=='spec' or tag(c)=='variant') resources(c)^ else []]

fn acquire(catalog,queue,options) map^ {
    var docs=catalog
    var todo=queue
    var i=0
    var bytes=0
    while (i<len(todo)) {
        let key=todo[i]
        if (docs[key]==null) {
            let check=if (i>=512) raise error("USD: dependency limit exceeded")
            let layer=input(key,'usda')^
            bytes=bytes+len(layer.source)^
            let quota=if (bytes>67108864) raise error("USD: layer budget exceeded")
            docs[key]=layer
            todo=unique([*todo,*[for (src in deps(layer,options.payloads!=false)^) resolve(key,src)^]])
        }
        i=i+1
    }
    return docs
}
pub fn document(source,options={}) map^ {
    let fmt=if (options.format!=null and options.format!='auto') options.format
        else if (source is binary and source[0]==80 and source[1]==75) 'usdz'
        else if (source is string and ends_with(source,".usdz")^) 'usdz' else 'auto'
    let doc=if (source is element) source else if (source is binary) parse(source,fmt)^ else input(source,fmt)^
    if (tag(doc)=='usdPackage') {
        let layers=map([for (c in kids(doc) where tag(c)^=='usdLayer') (c.key,c)])
        let assets=map([for (c in kids(doc) where tag(c)^=='resource') (c.key,c.data)]);
        {root:doc.root,layers:layers,assets:assets,packaged:true}
    } else if (tag(doc)=='usdLayer') {
        let key=if (source is string) source else fallback(doc.key,"model.usda")
        let base=map([(key,doc)])
        let layers=if (source is string) acquire(base,[for (src in deps(doc,options.payloads!=false)^) resolve(key,src)^],options)^ else base
        let assets=if (source is string and options.assets!=false)
            (let names=unique([for (k,layer in layers) for (src in resources(layer)^) resolve(string(k),src)^]),
             map([for (asset_path in names) (asset_path,input(asset_path,'binary')^)])) else {};
        {root:key,layers:layers,assets:assets}
    } else raise error("USD: expected a text layer or package")
}
fn layer_stack(doc,key,chain) array^ {
    let layer=doc.layers[key]
    let check=if (layer==null) raise error("USD: missing or binary layer "++key)
        else if (contains(chain,key)^ or len(chain)>48) raise error("USD: cyclic or deep sublayer "++key)
    let supported=if (meta(layer,"relocates")^!=null) raise error("USD: unsupported relocates in "++key)
    let sub=[for (arc in seq(meta(layer,"subLayers"))^) *layer_stack(doc,resolve(key,arc.src)^,[*chain,key])^];
    [{node:layer,key:key,source:"",from:"",to:""},*sub]
}
fn children(rows) array^ => [for (r in rows) for (c in kids(r.node)^ where tag(c)^=='spec')
    {*:r,node:c,source:r.source++"/"++c.name}]
fn select_path(rows,path) array^ {
    var result=rows
    let parts=split(path,"/")
    var i=1
    while (i<len(parts)) {
        result=[for (r in children(result)^ where r.node.name==parts[i]) r]
        i=i+1
    }
    return result
}
// Evaluate edits weak to strong. Retain the anchor of each individual arc.
fn arcs(rows,key) array^ => list_edits([for (r in rows) for (f in kids(r.node)^ where tag(f)^=='meta' and f.key==key)
    {key:r.key,op:f.op,value:f.value}])^
fn list_values(items) array^ => [for (x in list_edits([for (p in items) {op:p.field.op,value:p.value}])^) x.arc]
fn list_edits(edits) array^ {
    var result=[]
    var i=len(edits)
    while (i>0) {
        i=i-1
        let e=edits[i], op=e.op
        let entries=seq(e.value)
        let rest=[for (x in result where not contains(entries,x.arc)^) x]
        let add=[for (v in entries) {key:e.key,arc:v}]
        result=if (op==null) add else if (op=="delete") rest else if (op=="prepend") [*add,*rest]
            else if (op=="append" or op=="add") [*rest,*add] else raise error("USD: unsupported list ordering")
    }
    return result
}
fn selected_variants(selections) map^ => map([for (m in reverse(selections)^) for (k,v in m) (string(k),v)])
fn extend(ctx,rows,path,chain) array^ {
    let check=if (len(chain)>40) raise error("USD: reference depth at "++path)
    let supported=if (any([for (r in rows) meta(r.node,"relocates")^!=null])) raise error("USD: unsupported relocates at "++path)
    let selections=[for (r in rows where meta(r.node,"variants")^!=null) meta(r.node,"variants")^]
    let choices={*:selected_variants(selections)^,*:fallback(ctx.options.variants[path],{})}
    let variants=[for (r in rows) for (v in kids(r.node)^ where tag(v)^=='variant' and
        choices[v.set]==v.name) {*:r,node:v,variant:v.name}]
    let local=[*rows,*variants]
    let linked=[for (kind in ["inherits","references","payload","specializes"] where kind!="payload" or ctx.options.payloads!=false)
        for (entry in arcs(local,kind)^,
            let arc=entry.arc, let key=if (arc.src==null) entry.key else resolve(entry.key,arc.src)^,
            let base=layer_stack(ctx.doc,key,[])^,
            let target=if (arc is string) arc else if (arc.target!=null) arc.target else "/"++fallback(meta(base[0].node,"defaultPrim"),""),
            let token=key++"#"++target,
            let refs=select_path(base,target)^,
            let valid=if (target=="/" or len(refs)==0 or contains(chain,token)^) raise error("USD: missing or cyclic target "++token))
            {kind:kind,rows:extend(ctx,[for (x in refs) {*:x,from:target,to:path}],path,[*chain,token])^}];
    [*rows,*[for (x in linked where x.kind=="inherits") *x.rows],*variants,
        *[for (x in linked where x.kind!="inherits") *x.rows]]
}
fn remap(r,value) any^ =>
    if (r.from=="" or not (value is string)) value
    else if (value==r.from or starts_with(value,r.from++"/")^ or starts_with(value,r.from++".")^)
        r.to++slice(value,len(r.from)^) else value
fn field_value(r,f) any^ {
    let v=f.value;
    if (f.dtype=="rel" or ends_with(f.key,".connect")^) (
        if (v is array) [for (x in v) remap(r,x)^] else remap(r,v)^)
    else if (tag(v)=='block') null else v
}
// A stronger default can override the value without changing weaker metadata.
fn resolved(rows,path) map^ {
    let fields=[for (r in rows) for (f in kids(r.node)^ where tag(f)^=='prop')
        {field:f,key:r.key,source:r.source,variant:r.variant,value:field_value(r,f)^}]
    let values=[for (p in fields where p.field.begin!=null) p]
    let by_key=map([for (p in reverse(values)) (p.field.key,p)])
    let notes=[for (p in fields) for (m in kids(p.field)^) {prop:p.field.key,field:m,key:p.key}]
    let valid=if (any([for (p in fields where p.field.op!=null) p.field.dtype!="rel" and not ends_with(p.field.key,".connect")^]))
        raise error("USD: unsupported property list edit at "++path);
    map([for (k,b in by_key,
        let metadata=map([for (m in reverse(notes) where m.prop==string(k)^) (m.field.key,m)]),
        let edits=[for (p in values where p.field.key==string(k)^) p],
        let v=if (b.field.op==null) b.value else list_values(edits)^)
        (string(k),{*:b,metadata:metadata,value:v})])
}
fn descend(ctx,parents,parent,depth) array^ {
    let check=if (depth>70) raise error("USD: scene too deep at "++parent)
    let all_rows=children(parents)^
    let labels=unique([for (r in all_rows) r.node.name]);
    [for (label in labels, let path=parent++"/"++label,
        let local=[for (r in all_rows where r.node.name==label) r],
        let rows=extend(ctx,local,path,[])^,
        let active=[for (r in rows where meta(r.node,"active")^!=null) meta(r.node,"active")][0],
        let kind=[for (r in rows where r.node.kind!="over" and tag(r.node)^=='spec') r.node.kind][0]
        where active!=false and kind=="def")
        *(let schema=[for (r in rows where r.node.schema!=null) r.node.schema][0],
          let bindings=resolved(rows,path)^,
          let values=map([for (k,b in bindings) (string(k),b.value)]),
          let apis=[for (e in arcs(rows,"apiSchemas")^) e.arc],
          let obj={path:path,parent:parent,name:label,schema:schema,v:values,bindings:bindings,apis:apis,rows:rows},
          [obj,*descend(ctx,rows,path,depth+1)^])]
}
pub fn compose(doc,options={}) map^ {
    let layers=layer_stack(doc,doc.root,[])^
    let all_layers=if (doc.session==null) layers else [*layer_stack(doc,doc.session,[])^,*layers]
    let root=layers[0].node
    let records=descend({doc:doc,options:options},all_layers,"",0)^
    let scale=fallback(meta(root,"metersPerUnit"),0.01), mass=fallback(meta(root,"kilogramsPerUnit"),1.0)
    let up=fallback(meta(root,"upAxis"),"Y")
    let valid=if (scale<=0 or mass<=0 or not contains(["Y","Z"],up)^) raise error("USD: invalid stage units")
    let objects=map([for (o in records) (o.path,o)])
    let ids=map([for (i,o in records) (o.path,"object-"++string(i))]);
    {document:doc,objects:objects,items:records,ids:ids,units:scale,mass:mass,up:up,options:options}
}
