// D9.1.1v4: native storage, Lambda authoring and projection.
import crate: .usdc
import stage: .stage
import u: .usd_layer
import writer: .usd_write
import graph: .graph
import paths: lambda.io.path

pub fn read_stage(source,options={}) map^ => stage.compose(source,options)^
pub fn from_scene(scene,options={}) element^ => writer.layer(scene,options)^
pub fn load(source,options={}) element^ => stage.project(read_stage(source,options)^,options)^.group
fn local_key(key,prefix) string^ {
    let local=if (prefix!="" and starts_with(key,prefix)^) slice(key,len(prefix)) else key
    let check=if (starts_with(local,"/")^ or starts_with(local,"../")^ or (prefix!="" and not starts_with(key,prefix)^))
        raise error("USD: dependency outside package root "++key);
    local
}
// Rename dependencies only in composition arcs, never in unrelated strings or asset attributes.
fn text_key(key) string^ => if (ends_with(lower(key),".usdc")^) slice(key,0,len(key)-1)++"a" else key
fn member_key(key,crates) string^ {
    if (not crates) text_key(key)^
    else if (ends_with(lower(key),".usda")^) slice(key,0,len(key)-1)++"c"
    else if (ends_with(lower(key),".usd")^) key++"c"
    else key
}
fn package_arc(a,crates) element^ {
    if (a.src==null or member_key(a.src,crates)^==a.src) a else {
        let attrs={*:map(a),src:member_key(a.src,crates)^};
        <arc *:attrs,*u.kids(a)>
    }
}
fn package_tree(node,crates) element^ {
    let tag=u.tag(node)
    if (u.is_arc_field(node)) {
        let v=if (node.value is array) [for (a in node.value) package_arc(a,crates)^] else package_arc(node.value,crates)^
        let updated={*:map(node),value:v};
        <meta *:updated,*u.kids(node)>
    } else if (tag=='usdLayer' or tag=='spec' or tag=='variant') {
        let attrs=map(node)
        let children=[for (c in u.kids(node)) package_tree(c,crates)^];
        if (tag=='usdLayer') <usdLayer *:attrs,*children>
        else if (tag=='spec') <spec *:attrs,*children>
        else <variant *:attrs,*children>
    } else node
}
fn package_text(layer) string^ {
    if (layer.source==null) {
        let rename=any([for (src in u.deps(layer)^) text_key(src)^!=src])
        return format(if (rename) package_tree(layer,false)^ else layer,'usda')^
    }
    let arcs=[for (f in u.arc_fields(layer)^)
        for (a in u.seq(f.value)^ where a.src!=null and text_key(a.src)^!=a.src order by f.begin desc)
        {field:f,src:a.src}]
    var result=layer.source
    var i=0
    while (i<len(arcs)) {
        let f=arcs[i].field
        var part=slice(result,f.begin,f.end)
        while (i<len(arcs) and arcs[i].field.begin==f.begin) {
            let src=arcs[i].src
            part=replace(part,"@"++src++"@","@"++text_key(src)^++"@")
            i=i+1
        }
        result=slice(result,0,f.begin)++part++slice(result,f.end)
    }
    return result
}
pub fn package(source,options={}) element^ {
    let encoding=u.fallback(options.encoding,'usda')
    let supported=if (encoding!='usda' and encoding!='usdc') raise error("USD: invalid layer encoding")
    let crates=encoding=='usdc'
    let doc=stage.document(source)^
    let root=if (doc.packaged==true) doc.root else paths.basename(doc.root)^
    let base=paths.dirname(doc.root)^
    let prefix=if (base=="." or doc.packaged==true) "" else base++"/"
    let members=[for (key,layer in doc.layers,
        let local=local_key(string(key),prefix)^,
        let valid=if (any([for (src in u.resources(layer)^) doc.assets[u.resolve(string(key),src)^]==null]) or
            any([for (src in u.deps(layer)^) doc.layers[u.resolve(string(key),src)^]==null]))
            raise error("USD: dependency outside package or missing at "++string(key)))
        if (crates) <resource key:member_key(local,true)^,data:crate.encode(package_tree(layer,true)^)^>
        else <usdLayer key:text_key(local)^,source:package_text(layer)^>]
    let resources=[for (key,data in doc.assets) <resource key:local_key(string(key),prefix)^,data:data>];
    let keys=[for (r in [*members,*resources]) r.key]
    let check=if (len(unique(keys))!=len(keys)) raise error("USD: duplicate member after layer conversion");
    <usdPackage root:member_key(root,crates)^,*members; *resources>
}
fn baked(n) array^ {
    if (u.tag(n)=='material' and n.type=='graph' and graph.procedural(n))
        [{key:graph.asset_name(n)^,data:graph.bake(n)^}]
    else [for (child in u.kids(n)) *baked(child)^]
}
pub fn encode(source,fmt='usda',options={}) any^ {
    let authored=source is map or u.tag(source)=='stage' or u.tag(source)=='usdPackage' or u.tag(source)=='usdLayer'
    let doc=if (authored)
        stage.document(source,options)^ else stage.document(writer.layer(source,options)^)^
    let key=u.fallback(options.layer,doc.root)
    let check=if (doc.layers[key]==null) raise error("USD: missing layer "++key)
    let textures=if (fmt=='usdz' and not authored) baked(source)^ else []
    let assets={*:doc.assets,*:u.fallback(options.resources,{})}
    let generated=map([for (t in textures) (t.key,t.data)])
    let valid=if (len(generated)!=len(textures) or any([for (t in textures) assets[t.key]!=null]))
        raise error("USD: graph texture name collision, give each procedural material a unique ID")
    let node=if (fmt=='usdz') package({*:doc,assets:{*:assets,*:generated}},options)^ else doc.layers[key];
    if (fmt=='usdc') crate.encode(node)^ else format(node,fmt)^
}
pub fn format_native(source,target,options=null) any^ => encode(source,symbol(target),u.fallback(options,{}))^
