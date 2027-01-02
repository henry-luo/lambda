// D10.1.11v2: resolve surface graphs. Only declarative surfaces are projected.
import u: .usd_layer
import geo: .usd_geometry
import graph: .graph

pub let slots=[["texture","diffuseColor","rgb","color3f"],["emissive-texture","emissiveColor","rgb","color3f"],
    ["normal-texture","normal","rgb","normal3f"],["occlusion-texture","occlusion","r","float"],
    ["metal-rough-texture","metallic","b","float"],["metal-rough-texture","roughness","g","float"],
    ["clearcoat-texture","clearcoat","r","float"],["clearcoat-roughness-texture","clearcoatRoughness","g","float"]]
pub let wrap={repeat:10497,clamp:33071,mirror:33648}
pub fn color(v) string^ => graph.hex(v)^
fn binding(stage,o,key) any^ {
    let parent=if (o.parent!="") binding(stage,stage.objects[o.parent],key)^
    let own=o.bindings[key];
    if (parent.metadata.bindMaterialAs.field.value=="strongerThanDescendants" or own==null) parent else own
}
fn socket(stage,o,port,chain=[]) any^ {
    let refs=u.seq(o.v[port++".connect"])
    let valid=if (len(refs)>1 or len(chain)>48 or (len(refs)>0 and contains(chain,refs[0])^))
        raise error("USD: cyclic or multiple shader inputs at "++o.path++"."++port)
    if (len(refs)==0) {node:o,port:port,value:o.v[port],field:o.bindings[port]}
    else {
        let pair=split(refs[0],".")^
        let source=stage.objects[pair[0]]
        let check=if (source==null or len(pair)!=2) raise error("USD: broken shader connection "++refs[0]);
        socket(stage,source,pair[1],[*chain,refs[0]])^
    }
}
fn parameter(stage,o,key,default_value) any^ {
    let source=socket(stage,o,"inputs:"++key)^;
    if (source.value!=null) source.value
    else if (source.node.path!=o.path) raise error("USD: unsupported shader computation at "++source.node.path)
    else default_value
}
let identity=[1,0,0,0,1,0]
fn coordinates(stage,o,source,chain) map^ {
    let node=source.node,id=node.v["info:id"]
    let valid=if (len(chain)>24 or contains(chain,node.path)^) raise error("USD: cyclic UV graph at "++node.path)
    if (id=="UsdPrimvarReader_float2") {
        let attr="primvars:"++parameter(stage,node,"varname","st")^
        let keys=geo.uv_keys(if (o.schema=="GeomSubset") stage.objects[o.parent] else o)^
        let index=if (attr==keys[0]) 0 else if (attr==keys[1]) 1 else raise error("USD: unbound UV set at "++o.path);
        {index:index,matrix:identity}
    } else if (id=="UsdTransform2d") {
        let input_uv=coordinates(stage,o,socket(stage,node,"inputs:in")^,[*chain,node.path])^
        let angle=parameter(stage,node,"rotation",0)^*math.pi/180
        let scale=parameter(stage,node,"scale",[1,1])^
        let offset=parameter(stage,node,"translation",[0,0])^
        let m=input_uv.matrix
        let row_x=slice(m,0,3)*scale[0],row_y=slice(m,3,6)*scale[1];
        {index:input_uv.index,matrix:[*(row_x*cos(angle)-row_y*sin(angle)+[0,0,offset[0]]),
            *(row_x*sin(angle)+row_y*cos(angle)+[0,0,offset[1]])]}
    } else raise error("USD: unsupported UV graph at "++node.path)
}
fn image(stage,o,node,slot) element^ {
    let image_field=socket(stage,node,"inputs:file")^.field
    let uv=if (node.v["inputs:st.connect"]==null) {} else coordinates(stage,o,socket(stage,node,"inputs:st")^,[])^
    let space=parameter(stage,node,"sourceColorSpace","auto")^
    let sampler=map([for (i,k in ["wrapS","wrapT"],let mode=parameter(stage,node,k,"useMetadata")^
        where mode!="useMetadata") (if (i==0) "wrap-s" else "wrap-t",
            if (wrap[mode]==null) raise error("USD: unsupported wrap mode "++mode) else wrap[mode])])
    let check=if (not contains(["raw","auto","sRGB"],space)) raise error("USD: unsupported texture color space")
    texture(stage,o,image_field,slot,uv,sampler,space)^
}
fn texture(stage,o,image_field,slot,uv,sampler,space) element^ {
    let key=u.resolve(image_field.key,image_field.value)^
    let bytes=stage.document.assets[key]
    let valid=if (bytes==null and stage.document.packaged==true) raise error("USD: missing package texture "++key)
    let src=if (bytes==null) key else graph.image_uri(bytes,if (ends_with(key,".png")) "png" else "jpeg")^
    let id=stage.ids[o.path]++"-"++slot;
    <texture *:if (slot=="texture") {} else {id:id},src:src,*:sampler,
        *:if (uv.index==null) {} else {'uv-set':uv.index,'uv-transform':uv.matrix},
        *:if (space=="auto") {} else {'color-space':if (space=="sRGB") 'srgb' else 'linear'}>
}
// Radiant samples normals as 2*texel-1 and mixes occlusion with white.
// Only bake sample transforms that have the same meaning in a material slot.
fn factor(stage,b) any^ {
    if (not b.texture) b.value else {
        let scale=parameter(stage,b.node,"scale",[1,1,1,1])^
        let bias=parameter(stage,b.node,"bias",[0,0,0,0])^
        let normal=b.slot=="normal-texture"
        let ao=b.slot=="occlusion-texture"
        let index=if (b.port=="outputs:r") 0 else if (b.port=="outputs:g") 1 else 2
        let ok=if (normal) scale[0]==scale[1] and scale[2]==2 and bias[0]==0-scale[0]/2 and bias[1]==bias[0] and bias[2]== -1
            else if (ao) abs(bias[0]+scale[0]-1)<1e-6
            else if (b.port=="outputs:rgb") all([for (x in take(bias,3)) x==0]) else bias[index]==0
        let check=if (not ok) raise error("USD: unrepresentable scale or bias at "++b.node.path);
        if (b.port=="outputs:rgb") slice(scale,0,3) else scale[index]
    }
}
fn surface(stage,o,mat) map^ {
    let root=socket(stage,mat,"outputs:surface")^
    let shader=root.node
    let supported_surface=if (shader.v["info:id"]!="UsdPreviewSurface") { raise error("USD: unsupported surface shader at "++shader.path) }
    let valid=if (root.port!="outputs:surface") raise error("USD: unsupported surface at "++mat.path)
    let supported=[*[for (r in slots) r[1]],"opacity","opacityThreshold","ior"]
    let checked=if (parameter(stage,shader,"useSpecularWorkflow",0)^!=0 or parameter(stage,shader,"displacement",0)^!=0 or
        any([for (k,b in shader.bindings where ends_with(string(k),".connect")^)
            not contains([for (v in supported) "inputs:"++v++".connect"],string(k))^]))
        raise error("USD: unsupported preview surface input at "++shader.path)
    let inputs=map([for (rule in slots,let value=socket(stage,shader,"inputs:"++rule[1])^,
        let texture=value.node.v["info:id"]=="UsdUVTexture",
        let check=if (texture and value.port!="outputs:"++rule[2] or
            (not texture and value.node.path!=shader.path and value.value==null))
            raise error("USD: incompatible shader output "++value.node.path++"."++value.port))
        (rule[1],{*:value,texture:texture,slot:rule[0]})])
    let metal=inputs.metallic,rough=inputs.roughness
    let packed=if (metal.texture!=rough.texture or (metal.texture and metal.node.path!=rough.node.path))
        raise error("USD: metallic B and roughness G require one packed texture at "++mat.path)
    let images=map([for (k,b in inputs where b.texture and string(k)^!="roughness") (b.slot,image(stage,o,b.node,b.slot)^)])
    let links=map([for (k,t in images where string(k)^!="texture") (string(k),t.id)])
    let factors=map([for (k,b in inputs) (string(k),factor(stage,b)^)])
    let intensity=if (factors.emissiveColor==null) 1 else max([1,*factors.emissiveColor])
    let alpha=socket(stage,shader,"inputs:opacity")^
    let opacity=if (alpha.value!=null) alpha.value else if (alpha.node.path==shader.path) 1
        else if (alpha.port=="outputs:a" and alpha.node.path==inputs.diffuseColor.node.path)
            parameter(stage,alpha.node,"scale",[1,1,1,1])^[3]
        else raise error("USD: separate opacity texture at "++mat.path)
    let cutoff=parameter(stage,shader,"opacityThreshold",0)^
    let ior=parameter(stage,shader,"ior",null)^
    let physical=ior!=null or factors.clearcoat!=null or factors.clearcoatRoughness!=null
    let attrs={*:links,type:if (physical) 'physical' else 'standard',
        color:color(u.fallback(factors.diffuseColor,[0.18,0.18,0.18]))^,
        metalness:u.fallback(factors.metallic,0),roughness:u.fallback(factors.roughness,0.5),opacity:opacity,
        *:if (cutoff>0) {'alpha-mode':'mask','alpha-cutoff':cutoff} else if (opacity<1 or alpha.port=="outputs:a") {'alpha-mode':'blend',transparent:true} else {},
        *:if (physical) {ior:u.fallback(ior,1.5),clearcoat:u.fallback(factors.clearcoat,0),
            'clearcoat-roughness':u.fallback(factors.clearcoatRoughness,0.01)} else {},
        *:if (inputs.normal.texture) {'normal-scale':factors.normal[0]/2} else {},
        *:if (inputs.occlusion.texture) {'occlusion-strength':factors.occlusion} else {},
        *:if (factors.emissiveColor==null) {} else {emissive:color(factors.emissiveColor/intensity)^,'emissive-intensity':intensity}};
    {attrs:attrs,images:images}
}
pub fn prepare(stage,o,options) map^ {
    let key=if (options.materialPurpose==null) "material:binding" else "material:binding:"++options.materialPurpose
    let b=u.fallback(binding(stage,o,key)^,binding(stage,o,"material:binding")^)
    let refs=u.seq(b.value)
    let mat=stage.objects[refs[0]]
    let checked=if (len(refs)>1 or (len(refs)==1 and mat==null)) raise error("USD: unresolved material at "++o.path)
    let resolved=if (mat==null) {} else if (options.preview==true) (surface(stage,o,mat) ^ { {fallback:true} }) else surface(stage,o,mat)^
    let base=resolved.images.texture
    let attrs=u.fallback(resolved.attrs,{type:'standard',color:"#ffffff",metalness:0,roughness:0.5,opacity:1})
    let side=if (o.v.doubleSided==true) 'double' else 'front';
    {material:<material *:attrs,side:side,*u.seq(base)>,
        resources:[for (k,t in u.fallback(resolved.images,{})^ where string(k)^!="texture") t],fallback:resolved.fallback}
}
