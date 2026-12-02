// D9.3.4: adapt VRM 0.x MToon only in the render projection, never in the retained document.
import glb: lambda.scene.glb
import t: lambda.scene.transform

fn value(fields, key, fallback) => if (fields[key] == null) fallback else fields[key]
fn gamma(values, alpha_linear) array^ {
    let checked = if (not t.vector(values,4)^ or any([for (v in values) v < 0 or v > 1]))
        raise error("vrm 0: invalid MToon color");
    [for (i, v in values) if (i == 3 and alpha_linear) v else v ** 2.2]
}
fn texture(index, transform) any^ {
    if (index == null) null else if (not (index is int and index >= 0)) raise error("vrm 0: invalid MToon texture index")
    else {*:{index:index},*:(if (transform == null) {} else {extensions:{KHR_texture_transform:transform}})}
}
fn transform_for(fields) any^ {
    let source = fields["_MainTex"];
    if (source == null) null else if (not t.vector(source,4)^) raise error("vrm 0: invalid MToon texture transform")
    else {offset:[source[0],1-source[3]-source[1]],scale:[source[2],source[3]]}
}
fn projected(material, source) map^ {
    let floats = if (source.floatProperties == null) {} else source.floatProperties
    let vectors = if (source.vectorProperties == null) {} else source.vectorProperties
    let textures = if (source.textureProperties == null) {} else source.textureProperties
    let keywords = if (source.keywordMap == null) {} else source.keywordMap
    let checked_maps = if (not (floats is map and vectors is map and textures is map and keywords is map))
        raise error("vrm 0: invalid MToon property maps")
    let base = gamma(value(vectors,"_Color",[1,1,1,1]),true)^
    let shade = gamma(value(vectors,"_ShadeColor",[0.97,0.81,0.86,1]),true)^
    let emission = gamma(value(vectors,"_EmissionColor",[0,0,0,1]),true)^
    let transform = transform_for(vectors)^
    let base_map = texture(textures["_MainTex"],transform)^
    let shade_map = texture(textures["_ShadeTexture"],transform)^
    let normal_map = texture(textures["_BumpMap"],transform)^
    let emission_map = texture(textures["_EmissionMap"],transform)^
    let old_shift = value(floats,"_ShadeShift",0)
    let old_toony = value(floats,"_ShadeToony",0.9)
    let cull = value(floats,"_CullMode",2)
    let normal_scale = value(floats,"_BumpScale",1)
    let cutoff = value(floats,"_Cutoff",0.5)
    let valid = if (not t.numeric(old_shift) or old_shift < -1 or old_shift > 1 or not t.numeric(old_toony) or
        old_toony < 0 or old_toony > 1 or not contains([0,2],cull)^ or not t.numeric(normal_scale) or
        not t.numeric(cutoff) or cutoff < 0 or cutoff > 1 or
        (keywords["_ALPHABLEND_ON"] != null and not (keywords["_ALPHABLEND_ON"] is bool)) or
        (keywords["_ALPHATEST_ON"] != null and not (keywords["_ALPHATEST_ON"] is bool)))
        raise error("vrm 0: unsupported MToon properties")
    let toony = old_toony + (1-old_toony)*(0.5+0.5*old_shift)
    let shift = 0-old_shift-(1-toony)
    let alpha = if (keywords["_ALPHABLEND_ON"] == true) "BLEND" else if (keywords["_ALPHATEST_ON"] == true) "MASK" else "OPAQUE"
    let extension = {specVersion:"1.0",shadeColorFactor:[shade[0],shade[1],shade[2]],
        shadingShiftFactor:shift,shadingToonyFactor:toony,
        *:(if (shade_map == null) {} else {shadeMultiplyTexture:shade_map})}
    let pbr = {baseColorFactor:base,*:(if (base_map == null) {} else {baseColorTexture:base_map})}
    let existing = if (material.extensions is map) material.extensions else {};
    {*:material,pbrMetallicRoughness:pbr,alphaMode:alpha,doubleSided:cull == 0,
        *:(if (alpha == "MASK") {alphaCutoff:cutoff} else {}),
        emissiveFactor:[emission[0],emission[1],emission[2]],
        *:(if (normal_map == null) {} else {normalTexture:{*:normal_map,scale:normal_scale}}),
        *:(if (emission_map == null) {} else {emissiveTexture:emission_map}),
        extensions:{*:existing,VRMC_materials_mtoon:extension}}
}
pub fn project(document: element) map^ {
    let json = document.json
    let source = json.extensions.VRM.materialProperties
    let materials = if (json.materials == null) [] else json.materials
    let properties = if (source == null) [] else source
    let checked = if (not (properties is array and materials is array)) raise error("vrm 0: invalid material properties")
    let changed = any([for (entry in properties) entry.shader == "VRM/MToon"])
    let invalid = if (len(properties) > len(materials)) raise error("vrm 0: material index is out of bounds")
    let revised = [for (i, material in materials)
        if (i < len(properties)^ and properties[i].shader == "VRM/MToon") projected(material,properties[i])^ else material]
    let used = if (json.extensionsUsed == null) [] else json.extensionsUsed
    let checked_used = if (not (used is array)) raise error("vrm 0: invalid extension list")
    let next = if (not changed) document else glb.replace_json(document,{*:json,materials:revised,
        extensionsUsed:if (contains(used,"VRMC_materials_mtoon")^) used else [*used,"VRMC_materials_mtoon"]})^;
    {document:next,changed:changed}
}
