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
pub fn is_arc_field(c,payloads=true) bool => tag(c)=='meta' and
    (c.key=="subLayers" or c.key=="references" or (payloads and c.key=="payload"))
pub fn arc_fields(n,payloads=true) array^ =>
    [for (c in kids(n)) *if (is_arc_field(c,payloads)) [c]
        else if (tag(c)=='spec' or tag(c)=='variant') arc_fields(c,payloads)^ else []]
pub fn deps(n,payloads=true) array^ =>
    [for (f in arc_fields(n,payloads)^) for (a in seq(f.value)^ where a.src!=null) a.src]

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
            let layer=input(key,'usd')^
            bytes=bytes+(if (layer.byteLength!=null) layer.byteLength else len(layer.source)^)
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
        // The archive keeps original Crate bytes for lossless package passthrough.
        let resources=[for (c in kids(doc) where tag(c)^=='resource') c]
        let crates=map([for (c in resources where ends_with(lower(c.key),".usdc")^ or ends_with(lower(c.key),".usd")^)
            (c.key,parse(c.data,'usdc')^)])
        let assets=map([for (c in resources where crates[c.key]==null) (c.key,c.data)]);
        {root:doc.root,layers:{*:layers,*:crates},assets:assets,packaged:true}
    } else if (tag(doc)=='usdLayer') {
        let key=if (source is string) source else fallback(doc.key,"model.usda")
        let base=map([(key,doc)])
        let layers=if (source is string) acquire(base,[for (src in deps(doc,options.payloads!=false)^) resolve(key,src)^],options)^ else base
        let assets=if (source is string and options.assets!=false)
            (let names=unique([for (k,layer in layers) for (src in resources(layer)^) resolve(string(k),src)^]),
             map([for (asset_path in names) (asset_path,input(asset_path,'binary')^)])) else {};
        {root:key,layers:layers,assets:assets}
    } else raise error("USD: expected a USD layer or package")
}
fn layer_stack(doc,key,chain) array^ {
    let layer=doc.layers[key]
    let check=if (layer==null) raise error("USD: missing layer "++key)
        else if (contains(chain,key)^ or len(chain)>48) raise error("USD: cyclic or deep sublayer "++key)
    let sub=[for (arc in seq(meta(layer,"subLayers"))^) *layer_stack(doc,resolve(key,arc.src)^,[*chain,key])^];
    [{node:layer,key:key,stackKey:fallback(chain[0],key),source:"",from:"",to:""},*sub]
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
fn arcs(rows,key) array^ => list_edits([for (i,r in rows) for (f in kids(r.node)^ where tag(f)^=='meta' and f.key==key)
    {row:i,key:r.key,stackKey:r.stackKey,op:f.op,value:f.value}])^
fn list_values(items) array^ => [for (x in list_edits([for (p in items) {row:p.row,op:p.field.op,value:p.value}])^) x.arc]
// Reorder moves each named item with the unmentioned items following it.
fn reorder_items(items,order) array^ {
    let anchors=[for (i,x in items where contains(order,x.arc)^) i]
    let groups=[for (j,i in anchors) {key:items[i].arc,items:slice(items,i,fallback(anchors[j+1],len(items)))^}];
    [*take(items,fallback(anchors[0],len(items))),*[for (key in unique(order)) for (g in groups where g.key==key) *g.items]]
}
// Within a single spec the operation kind determines the order, even if
// the text places a reorder before a prepend or deletion.
let precedence={delete:1,add:2,prepend:3,append:4,reorder:5}
fn list_edits(entries_by_layer) array^ {
    let edits=[for (e in entries_by_layer,let rank=e.row*6-fallback(precedence[e.op],0) order by rank) e]
    var result=[]
    var i=len(edits)
    while (i>0) {
        i=i-1
        let e=edits[i], op=e.op
        let entries=seq(e.value)
        let rest=[for (x in result where not contains(entries,x.arc)^) x]
        let add=[for (v in entries) {key:e.key,stackKey:e.stackKey,arc:v}]
        result=if (op==null) add else if (op=="delete") rest else if (op=="prepend") [*add,*rest]
            else if (op=="append") [*rest,*add]
            else if (op=="reorder") reorder_items(result,entries)^
            else if (op=="add") [*result,*[for (a in add where not any([for (x in result) x.arc==a.arc])) a]] else raise error("USD: unsupported list ordering")
    }
    return result
}
fn selected_variants(selections) map^ => map([for (m in reverse(selections)^) for (k,v in m) (string(k),v)])
fn selections(rows,strong) map^ => {*:selected_variants([for (r in rows where meta(r.node,"variants")^!=null) meta(r.node,"variants")^])^,*:strong}
fn selected_rows(rows,choices,depth) array^ {
    let check=if (depth>32) raise error("USD: variant nesting exceeded")
    let selected=[for (r in rows) for (v in kids(r.node)^ where tag(v)^=='variant' and choices[v.set]==v.name)
        {*:r,node:v,variant:v.name}];
    if (len(selected)==0) [] else [*selected,*selected_rows(selected,selections(selected,choices)^,depth+1)^]
}
fn extend(ctx,rows,path,chain,strong={}) array^ {
    let check=if (len(chain)>40) raise error("USD: reference depth at "++path)
    let choices=selections(rows,{*:strong,*:fallback(ctx.options.variants[path],{})})^
    let variants=selected_rows(rows,choices,0)^
    let local=[*rows,*variants]
    let linked=[for (kind in ["inherits","references","payload","specializes"] where kind!="payload" or ctx.options.payloads!=false)
        for (entry in arcs(local,kind)^,
            let arc=entry.arc, let key=if (arc.src==null) entry.stackKey else resolve(entry.key,arc.src)^,
            let base=layer_stack(ctx.doc,key,[])^,
            let target=if (arc is string) arc else if (arc.target!=null) arc.target else "/"++fallback(meta(base[0].node,"defaultPrim"),""),
            let token=key++"#"++target,
            let refs=select_path(base,target)^,
            let valid=if (target=="/" or len(refs)==0 or contains(chain,token)^) raise error("USD: missing or cyclic target "++token))
            {kind:kind,rows:extend(ctx,[for (x in refs) {*:x,from:target,to:path}],path,[*chain,token],choices)^}];
    [*rows,*[for (x in linked where x.kind=="inherits") *x.rows],*variants,
        *[for (x in linked where x.kind!="inherits") *x.rows]]
}
// Collect namespace edits before descent so a moved object can receive local opinions
// and its source path remains available for writeback.
fn relocations(row) array^ {
    let root=if (row.source=="") "/" else row.source;
    [*[for (move in seq(meta(row.node,"relocates")^)^)
        {from:paths.resolve_path(root,move.from)^,to:if (move.to=="") "" else paths.resolve_path(root,move.to)^}],
        *[for (child in children([row])^) *relocations(child)^]]
}
pub fn beneath(path,root) bool^ => path==root or starts_with(path,root++"/")^ or starts_with(path,root++".")^
fn moved_rows(ctx,stack_rows,move,anchor) array^ {
    let parts=drop(split(slice(move.from,len(anchor)),"/")^,1)
    var rows=stack_rows
    var parent=anchor
    var i=0
    while (i<len(parts)) {
        parent=parent++"/"++parts[i]
        let found=[for (r in children(rows)^ where r.node.name==parts[i]) r]
        rows=if (i+1<len(parts)) extend(ctx,found,parent,[])^ else found
        i=i+1
    }
    let valid=if (any([for (r in rows) r.from=="" or r.to==anchor and anchor!="" and r.stackKey==move.stackKey])) raise error("USD: relocation needs a remote source at "++move.from)
    return rows
}
fn placement(ctx,rows,entries,anchor) array^ {
    let valid=if (len(entries)>1024 or any([for (m in entries)
        m.from=="/" or m.to=="/" or any([for (n in entries)
            (m.from!=n.from and beneath(m.from,n.from)^) or (m.to!="" and beneath(m.to,n.from)^)])]))
        raise error("USD: overlapping or cyclic relocation")
    let moves=map([for (m in reverse(entries)) (m.from,m)])
    let dest=[for (k,m in moves where m.to!="") m.to]
    let unique_dest=if (len(unique(dest))!=len(dest)) raise error("USD: multiple relocation sources for one target");
    [for (k,m in moves) {*:m,rows:moved_rows(ctx,rows,m,anchor)^}]
}
// A referenced stack owns its own namespace edits. Mount those beneath the
// reference target before resolving connections and descending into children.
fn mounted(ctx,rows,path) map^ {
    let roots=[for (r in rows where r.to==path and r.source==r.from and r.variant==null)
        {key:r.stackKey,source:r.from,id:r.stackKey++"#"++r.from}]
    let unique_roots=[for (r in roots group by r.id as id into group) group[0]]
    let entries=[for (root in unique_roots) for (r in layer_stack(ctx.doc,root.key,[])^)
        for (move in relocations(r)^ where starts_with(move.from,root.source++"/")^)
        (let check=if (move.to!="" and not starts_with(move.to,root.source++"/")^)
            raise error("USD: relocation leaves referenced subtree at "++move.from),
         {stackKey:root.key,from:path++slice(move.from,len(root.source)),
          to:if (move.to=="") "" else path++slice(move.to,len(root.source))})]
    if (len(entries)==0) ctx else {
        let valid=if (any([for (e in entries) any([for (m in ctx.moves)
            beneath(e.from,m.from)^ or beneath(m.from,e.from)^ or (e.to!="" and (e.to==m.to or e.to==m.from))])]))
            raise error("USD: overlapping relocation stacks at "++path);
        {*:ctx,moves:[*ctx.moves,*placement(ctx,rows,entries,path)^]}
    }
}
fn relocate(moves,v) any^ {
    let m=[for (e in moves where beneath(v,e.from)^) e][0];
    if (m==null) v else if (m.to=="") null else m.to++slice(v,len(m.from))
}
// Dictionary keys compose recursively. Leaf descriptors preserve the declaration
// and literal in the layer that supplied that particular key.
fn dictionary(entries) map^ {
    let fields=[for (item in entries) for (c in kids(item.field.value)^) {key:item.key,field:c}]
    let children=[for (p in fields group by p.field.key as k into group)
        (let nested=if (tag(group[0].field.value)=='dictionary') dictionary([for (x in group where tag(x.field.value)^=='dictionary') x])^,
        {name:k,binding:group[0],value:if (nested==null) group[0].field.value else nested.value,children:nested.children})];
    {children:children,value:map([for (c in children) (c.name,c.value)])}
}
fn dictionaries(rows) map^ {
    let entries=[for (r in rows) for (f in kids(r.node)^ where tag(f)^=='meta' and tag(f.value)^=='dictionary') {key:r.key,field:f}];
    map([for (item in entries group by item.field.key as k into group) (k,dictionary(group)^)])
}
fn remap(r,value) any^ =>
    if (r.from=="" or not (value is string)) value
    else if (value==r.from or starts_with(value,r.from++"/")^ or starts_with(value,r.from++".")^)
        r.to++slice(value,len(r.from)^) else value
fn field_value(r,f,moves) any^ {
    let v=f.value;
    if (f.dtype=="rel" or ends_with(f.key,".connect")^) (
        if (tag(v)=='block') null else if (v is array) [for (x in v,let dest=relocate(moves,remap(r,x)^)^ where dest!=null) dest]
        else if (v==null) null else relocate(moves,remap(r,v)^)^)
    else if (tag(v)=='block') null else v
}
// A stronger default can override the value without changing weaker metadata.
fn resolved(rows,path,moves) map^ {
    let fields=[for (i,r in rows) for (f in kids(r.node)^ where tag(f)^=='prop')
        {row:i,field:f,key:r.key,source:r.source,variant:r.variant,value:field_value(r,f,moves)^}]
    let values=[for (p in fields where p.field.value!=null) p]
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
    let arrivals=[for (m in ctx.moves where m.to!="" and paths.dirname(m.to)^==parent) m]
    let labels=unique([*[for (r in all_rows) r.node.name],*[for (m in arrivals) paths.basename(m.to)^]]);
    [for (label in labels, let path=parent++"/"++label,
        let local=[*[for (r in all_rows where r.node.name==label) r],*[for (m in arrivals where m.to==path) *m.rows]],
        let removed=any([for (m in ctx.moves) m.from==path]),
        let rows=extend(ctx,local,path,[])^,
        let active=[for (r in rows where meta(r.node,"active")^!=null) meta(r.node,"active")][0],
        let kind=[for (r in rows where r.node.kind!="over" and tag(r.node)^=='spec') r.node.kind][0]
        where not removed and active!=false and kind=="def")
        *(let branch=mounted(ctx,rows,path)^,
          let schema=[for (r in rows where r.node.schema!=null) r.node.schema][0],
          let bindings=resolved(rows,path,branch.moves)^,
          let dicts=dictionaries(rows)^,
          let metadata=map([for (k,d in dicts) (string(k),d.value)]),
          let values=map([for (k,b in bindings) (string(k),b.value)]),
          let apis=[for (e in arcs(rows,"apiSchemas")^) e.arc],
          let obj={path:path,parent:parent,name:label,schema:schema,v:values,bindings:bindings,metadata:metadata,dictionaries:dicts,apis:apis,rows:rows},
          [obj,*descend(branch,rows,path,depth+1)^])]
}
pub fn compose(doc,options={}) map^ {
    let layers=layer_stack(doc,doc.root,[])^
    let all_layers=if (doc.session==null) layers else [*layer_stack(doc,doc.session,[])^,*layers]
    let root=layers[0].node
    let ctx={doc:doc,options:options}
    let moves=placement(ctx,all_layers,[for (r in all_layers) *relocations(r)^],"")^
    let records=descend({*:ctx,moves:moves},all_layers,"",0)^
    let scale=fallback(meta(root,"metersPerUnit"),0.01), mass=fallback(meta(root,"kilogramsPerUnit"),1.0)
    let up=fallback(meta(root,"upAxis"),"Y")
    let valid=if (scale<=0 or mass<=0 or not contains(["Y","Z"],up)^) raise error("USD: invalid stage units")
    let objects=map([for (o in records) (o.path,o)])
    let destinations=if (any([for (m in moves where m.to!="" and len(m.rows)^>0) objects[m.to]==null]))
        raise error("USD: missing relocation destination parent")
    let ids=map([for (i,o in records) (o.path,"object-"++string(i))]);
    {document:doc,objects:objects,items:records,ids:ids,units:scale,mass:mass,up:up,options:options}
}
