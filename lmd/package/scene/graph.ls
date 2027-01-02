// D10.1.11v2. A graph is ordered data. Each string names an earlier result.
// Linear RGB and scalar arithmetic are independent of the presentation backend.
import colors: lambda.color
import img: lambda.image

let scalars=["roughness","metalness","opacity","ior","clearcoat","clearcoat-roughness","emissive-intensity","normal-scale","occlusion-strength"]
let maps=["texture","normal-texture","occlusion-texture","metal-rough-texture","emissive-texture","clearcoat-texture","clearcoat-roughness-texture"]
let outputs=["color","emissive",*scalars,*maps]
fn finite(x) bool => x is number and abs(x)<=3.4028234e38
fn vector(x) bool => x is array and len(x)==3 and all([for (v in x) finite(v)])
fn checked(x) any^ {
    if (finite(x) or vector(x)) x
    else raise error("scene.graph: expected a finite scalar or RGB triple")
}
fn input_value(values,x) any^ {
    if (x is string) {
        if (values[x]==null) raise error("scene.graph: missing or forward reference "++x)
        else values[x]
    } else checked(x)^
}
fn texel(n,values,params,uv) any^ {
    let raster=params[n.key]
    let u=if (n.u==null) uv[0] else input_value(values,n.u)^
    let v=if (n.v==null) uv[1] else input_value(values,n.v)^
    let valid=if (not finite(u) or not finite(v) or not (raster is element) or name(raster)!='raster')
        raise error("scene.graph: sample requires a raster parameter and scalar UVs")
    let x=int(floor((u-floor(u))*raster.width))
    let y=raster.height - 1 - int(floor((v-floor(v))*raster.height))
    let rgba=img.sample(raster,x,y)^
    let channels={r:0,g:1,b:2,a:3}
    let index=channels[n.channel];
    if (n.channel==null or n.channel=='rgb') [for (i in 0 to 2) colors.linear_from_srgb(rgba[i]/255)^]
    else if (index==null) raise error("scene.graph: invalid sample channel")
    else checked(rgba[index]/255)^
}
fn evaluate(n,values,params,uv) any^ {
    let op=n.op
    if (op=='texture') {
        if (not (n.resource is string) or len(n.resource)==0) raise error("scene.graph: texture requires a resource ID")
        else {texture:n.resource}
    } else if (op=='parameter') checked(if (params[n.key]==null) n.default else params[n.key])^
    else if (op=='sample') texel(n,values,params,uv)^
    else if (op=='constant') checked(n.value)^
    else if (op=='u') uv[0]
    else if (op=='v') uv[1]
    else {
        let a=checked(input_value(values,n.a)^)^
        let unary=contains(['sin','cos','abs','saturate','one-minus','fract','floor'],op)
        let b=if (not unary) checked(input_value(values,n.b)^)^
        let w=if (op=='mix') input_value(values,n.weight)^
        let result=if (op=='add') a+b else if (op=='subtract') a-b
            else if (op=='multiply') a*b else if (op=='one-minus') 1-a
            else if (op=='mix' and finite(w)) a*(1-w)+b*w
            else if (op=='dot' and vector(a) and vector(b)) sum(a*b)
            else if (op=='sin' and finite(a)) sin(a)
            else if (op=='cos' and finite(a)) cos(a)
            else if (op=='fract' and finite(a)) a-floor(a)
            else if (op=='floor' and finite(a)) floor(a)
            else if (op=='step' and finite(a) and finite(b)) (if (b<a) 0 else 1)
            else if (op=='abs') abs(a)
            else if (op=='saturate') (if (a is number) max(0,min(1,a)) else [for (v in a) max(0,min(1,v))])
            else raise error("scene.graph: unsupported operation or input type");
        checked(result)^
    }
}
fn run(nodes,params,uv,i,values) map^ {
    if (i==len(nodes)) values
    else {
        let n=nodes[i]
        let valid=if (not (n is map) or not (n.id is string) or len(n.id)==0 or values[n.id]!=null)
            raise error("scene.graph: invalid or duplicate node ID")
        let result=evaluate(n,values,params,uv)^;
        run(nodes,params,uv,i+1,{*:values,*:map([(n.id,result)])})^
    }
}
fn terminal(k,x) any^ {
    if (contains(maps,k) and x.texture!=null) x.texture
    else if (contains(["color","emissive"],k) and vector(x) and all([for (v in x) v>=0 and v<=1])) x
    else if (contains(scalars,k) and finite(x) and x>=0 and
        (if (k=="ior") x>=1 else contains(["normal-scale","emissive-intensity"],k) or x<=1)) x
    else raise error("scene.graph: invalid surface socket "++k)
}
pub fn sample(m,uv=[0,0]) map^ {
    let valid=if (not (m.nodes is array) or len(m.nodes)>64 or not (m.surface is map) or len(m.surface)==0 or
        not (uv is array) or len(uv)!=2 or not finite(uv[0]) or not finite(uv[1]) or
        (m.parameters!=null and not (m.parameters is map))) raise error("scene.graph: invalid graph or UV")
    let values=run(m.nodes,m.parameters,uv,0,{})^;
    map([for (k,source in m.surface,let key=string(k),
        let check=if (not contains(outputs,key)^) raise error("scene.graph: unknown surface socket "++key))
        (key,terminal(key,input_value(values,source)^)^)])
}
fn rgb(v) array^ => [for (x in v) colors.srgb_from_linear(x)^]
pub fn hex(v) string^ => colors.hex(rgb(v)^)
pub fn image_uri(bytes,kind) string^ {
    let encoded=format(bytes,'json')^;
    "data:image/"++kind++";base64,"++slice(encoded,1,len(encoded)-1)
}
fn varying(n) bool => n.op=='u' or n.op=='v' or n.op=='sample'
pub fn procedural(m) bool => any([for (n in m.nodes) varying(n)])
fn varying_ids(nodes,i,ids) array^ {
    if (i==len(nodes)) ids
    else {
        let n=nodes[i]
        let varies=varying(n) or any([for (v in [n.a,n.b,n.weight] where v is string) contains(ids,v)^]);
        varying_ids(nodes,i+1,if (varies) [*ids,n.id] else ids)^
    }
}
fn bake_size(m) int^ {
    let size=if (m.resolution==null) 32 else m.resolution
    let ids=varying_ids(m.nodes,0,[])^
    let valid=if (not (size is int) or size<1 or size>256 or size*size*len(m.nodes)>262144 or
        m.surface.color==null or m.surface.texture!=null or any([for (k,v in m.surface where v is string)
            not contains(["color","opacity"],string(k))^ and contains(ids,v)^]))
        raise error("scene.graph: only base color and opacity may vary within the UV bake budget");
    size
}
fn pixel(m,uv) array^ {
    let v=sample(m,uv)^;
    [for (x in [*rgb(v.color)^,if (v.opacity==null) 1 else v.opacity]) u8(round(x*255))]
}
// Bake UV-dependent base colour and alpha at texel centres. Callers can
// package the bytes under a named asset or display an inline data URI.
pub fn bake(m) binary^ {
    let verified=sample(m)^
    let size=bake_size(m)^
    let pixels=[for (y in 0 to (size - 1)) for (x in 0 to (size - 1)) *pixel(m,[(x+0.5)/size,1-(y+0.5)/size])^]
    let raster=img.from_array(reshape(pixels,[size,size,4])^)^;
    img.encode(raster,{format:'png'})^
}
pub fn asset_name(m) string^ {
    let id=if (m.id==null) "surface" else string(m.id)
    let valid=if (len(id)==0 or contains(id,"/")^ or contains(id,"\\")^ or contains(id,"..")^)
        raise error("scene.graph: unsafe texture name");
    "graph_"++id++".png"
}
pub fn lower(m,asset=null) element^ {
    let attrs=map([for (k,v in m where contains(["id","name","side","alpha-mode","alpha-cutoff","transparent","depth-write"],string(k))^) (string(k),v)])
    let v=sample(m)^
    let blend=if (m.surface.opacity!=null and m["alpha-mode"]==null) {'alpha-mode':'blend',transparent:true} else {}
    let physical=any([for (key in ["ior","clearcoat","clearcoat-roughness","clearcoat-texture","clearcoat-roughness-texture"]) v[key]!=null])
    let baked=procedural(m)
    let factors=map([for (k,x in v where not baked or not contains(["color","opacity"],string(k))^)
        (string(k),if (x is array) hex(x)^ else x)])
    let children=if (baked) {
        let valid=bake_size(m)^
        let src=if (asset!=null) asset else image_uri(bake(m)^,"png")^;
        [<texture src:src>]
    } else [];
    <material type:if (physical) 'physical' else 'standard',*:attrs,*:blend,*:factors,*children>
}
