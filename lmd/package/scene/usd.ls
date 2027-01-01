// D9.1.1v4: native storage, Lambda authoring and projection.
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
pub fn package(source) element^ {
    let doc=stage.document(source)^
    let root=if (doc.packaged==true) doc.root else paths.basename(doc.root)^
    let base=paths.dirname(doc.root)^
    let prefix=if (base=="." or doc.packaged==true) "" else base++"/"
    let members=[for (key,layer in doc.layers,
        let local=local_key(string(key),prefix)^,
        let valid=if (any([for (src in u.resources(layer)^) doc.assets[u.resolve(string(key),src)^]==null]) or
            any([for (src in u.deps(layer)^) doc.layers[u.resolve(string(key),src)^]==null]))
            raise error("USD: dependency outside package or missing at "++string(key)))
        <usdLayer key:local,source:layer.source>]
    let resources=[for (key,data in doc.assets) <resource key:local_key(string(key),prefix)^,data:data>];
    <usdPackage root:root,*members; *resources>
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
    let check=if (doc.layers[key]==null) raise error("USD: missing text layer "++key)
    let textures=if (fmt=='usdz' and not authored) baked(source)^ else []
    let assets={*:doc.assets,*:u.fallback(options.resources,{})}
    let generated=map([for (t in textures) (t.key,t.data)])
    let valid=if (len(generated)!=len(textures) or any([for (t in textures) assets[t.key]!=null]))
        raise error("USD: graph texture name collision, give each procedural material a unique ID")
    let node=if (fmt=='usdz') package({*:doc,assets:{*:assets,*:generated}})^ else doc.layers[key];
    format(node,fmt)^
}
pub fn format_native(source,target,options=null) any^ => encode(source,symbol(target),u.fallback(options,{}))^
