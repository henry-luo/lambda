// D9.3.4: adapt VRM 0.x MToon only in the render projection, never in the retained document.
import glb: lambda.scene.glb
import t: lambda.scene.transform

fn value(fields, key, fallback) => if (fields[key] == null) fallback else fields[key]
fn gamma(values, alpha_linear, exponent=2.2) array^ {
    let checked = if (not t.vector(values,4)^ or any([for (v in values) v < 0 or v > 1]))
        raise error("vrm 0: invalid MToon color");
    [for (i, v in values) if (i == 3 and alpha_linear) v else v ** exponent]
}
// Projected references retain source glTF indices, so dangling indices are invalid.
fn texture(index, transform, gltf_textures) any^ {
    if (index == null) null else if (not (index is int and index >= 0 and index < len(gltf_textures)^ and
        gltf_textures[index] is map)) raise error("vrm 0: invalid MToon texture index")
    else {*:{index:index},*:(if (transform == null) {} else {extensions:{KHR_texture_transform:transform}})}
}
fn transform_for(fields) any^ {
    let source = fields["_MainTex"];
    if (source == null) null else if (not t.vector(source,4)^) raise error("vrm 0: invalid MToon texture transform")
    else {offset:[source[0],1-source[3]-source[1]],scale:[source[2],source[3]]}
}
fn legacy_depth(source) bool^ => source.shader == "VRM/UnlitTransparentZWrite" or source.floatProperties["_ZWrite"] == 1
fn legacy_queue_participant(source) bool^ => source.keywordMap["_ALPHABLEND_ON"] != null or
    source.shader == "VRM/UnlitTransparent" or source.shader == "VRM/UnlitTransparentZWrite"
// Preserve the relative order of legacy Unity queues within each depth-write group.
fn legacy_queue(source, properties) int^ {
    if (source.renderQueue == null) 0 else {
        let checked = if (not (source.renderQueue is int)) raise error("vrm 0: invalid material render queue")
        let queues = sort(unique([for (entry in properties where legacy_queue_participant(entry)^ and
            legacy_depth(entry)^ == legacy_depth(source)^ and entry.renderQueue != null) entry.renderQueue]))
        let invalid = if (any([for (queue in queues) not (queue is int)])) raise error("vrm 0: invalid material render queue")
        let positions = [for (i, queue in queues where queue == source.renderQueue) i];
        if (len(positions) == 0) 0 else if (legacy_depth(source)^) min(9,positions[0])
        else max(-9,positions[0]-len(queues)+1)
    }
}
fn projected(material, source, properties, gltf_textures) map^ {
    let floats = if (source.floatProperties == null) {} else source.floatProperties
    let vectors = if (source.vectorProperties == null) {} else source.vectorProperties
    let textures = if (source.textureProperties == null) {} else source.textureProperties
    let keywords = if (source.keywordMap == null) {} else source.keywordMap
    let checked_maps = if (not (floats is map and vectors is map and textures is map and keywords is map))
        raise error("vrm 0: invalid MToon property maps")
    let base = gamma(value(vectors,"_Color",[1,1,1,1]),true)^
    let shade = gamma(value(vectors,"_ShadeColor",[0.97,0.81,0.86,1]),true)^
    let rim = gamma(value(vectors,"_RimColor",[0,0,0,1]),true)^
    let outline_color = gamma(value(vectors,"_OutlineColor",[0,0,0,1]),true)^
    let emission = gamma(value(vectors,"_EmissionColor",[0,0,0,1]),true)^
    let transform = transform_for(vectors)^
    let base_map = texture(textures["_MainTex"],transform,gltf_textures)^
    let shade_map = texture(textures["_ShadeTexture"],transform,gltf_textures)^
    let rim_map = texture(textures["_RimTexture"],transform,gltf_textures)^
    let matcap_map = texture(textures["_SphereAdd"],transform,gltf_textures)^
    let outline_map = texture(textures["_OutlineWidthTexture"],transform,gltf_textures)^
    let uv_mask = texture(textures["_UvAnimMaskTexture"],transform,gltf_textures)^
    let normal_map = texture(textures["_BumpMap"],transform,gltf_textures)^
    let emission_map = texture(textures["_EmissionMap"],transform,gltf_textures)^
    let old_shift = value(floats,"_ShadeShift",0)
    let old_toony = value(floats,"_ShadeToony",0.9)
    let indirect = value(floats,"_IndirectLightIntensity",0.1)
    let rim_mix = value(floats,"_RimLightingMix",0)
    let rim_power = value(floats,"_RimFresnelPower",1)
    let rim_lift = value(floats,"_RimLift",0)
    let outline_mode = value(floats,"_OutlineWidthMode",0)
    let outline_width = value(floats,"_OutlineWidth",0)
    let outline_color_mode = value(floats,"_OutlineColorMode",0)
    let outline_mix = if (outline_color_mode == 1) value(floats,"_OutlineLightingMix",1) else 0
    let uv_x = value(floats,"_UvAnimScrollX",0)
    let uv_y = value(floats,"_UvAnimScrollY",0)
    let uv_rotation = value(floats,"_UvAnimRotation",0)
    let cull = value(floats,"_CullMode",2)
    let normal_scale = value(floats,"_BumpScale",1)
    let cutoff = value(floats,"_Cutoff",0.5)
    let valid = if (not t.numeric(old_shift) or old_shift < -1 or old_shift > 1 or not t.numeric(old_toony) or
        old_toony < 0 or old_toony > 1 or not t.numeric(indirect) or indirect < 0 or indirect > 1 or
        not t.numeric(rim_mix) or rim_mix < 0 or rim_mix > 1 or
        not t.numeric(rim_power) or rim_power < 0 or not t.numeric(rim_lift) or
        not contains([0,1,2],outline_mode)^ or not t.numeric(outline_width) or outline_width < 0 or
        not contains([0,1],outline_color_mode)^ or not t.numeric(outline_mix) or outline_mix < 0 or outline_mix > 1 or
        not t.numeric(uv_x) or not t.numeric(uv_y) or not t.numeric(uv_rotation) or
        not contains([0,2],cull)^ or not t.numeric(normal_scale) or
        not t.numeric(cutoff) or cutoff < 0 or cutoff > 1 or
        (keywords["_ALPHABLEND_ON"] != null and not (keywords["_ALPHABLEND_ON"] is bool)) or
        (keywords["_ALPHATEST_ON"] != null and not (keywords["_ALPHATEST_ON"] is bool)))
        raise error("vrm 0: unsupported MToon properties")
    let toony = old_toony + (1-old_toony)*(0.5+0.5*old_shift)
    let shift = 0-old_shift-(1-toony)
    let alpha = if (keywords["_ALPHABLEND_ON"] == true) "BLEND" else if (keywords["_ALPHATEST_ON"] == true) "MASK" else "OPAQUE"
    let zwrite = alpha == "BLEND" and legacy_depth(source)^
    let queue = if (alpha == "BLEND") legacy_queue(source,properties)^ else 0
    let extension = {specVersion:"1.0",shadeColorFactor:[shade[0],shade[1],shade[2]],
        shadingShiftFactor:shift,shadingToonyFactor:toony,giEqualizationFactor:1-indirect,parametricRimColorFactor:[rim[0],rim[1],rim[2]],
        rimLightingMixFactor:rim_mix,parametricRimFresnelPowerFactor:rim_power,parametricRimLiftFactor:rim_lift,
        outlineWidthMode:["none","worldCoordinates","screenCoordinates"][outline_mode],outlineWidthFactor:0.01*outline_width,
        outlineColorFactor:[outline_color[0],outline_color[1],outline_color[2]],outlineLightingMixFactor:outline_mix,
        uvAnimationScrollXSpeedFactor:uv_x,uvAnimationScrollYSpeedFactor:0-uv_y,uvAnimationRotationSpeedFactor:uv_rotation,
        transparentWithZWrite:zwrite,renderQueueOffsetNumber:queue,
        *:(if (shade_map == null) {} else {shadeMultiplyTexture:shade_map}),
        *:(if (rim_map == null) {} else {rimMultiplyTexture:rim_map}),
        *:(if (matcap_map == null) {} else {matcapTexture:matcap_map}),
        *:(if (outline_map == null) {} else {outlineWidthMultiplyTexture:outline_map}),
        *:(if (uv_mask == null) {} else {uvAnimationMaskTexture:uv_mask})}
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
    let textures = if (json.textures == null) [] else json.textures
    let properties = if (source == null) [] else source
    let checked = if (not (properties is array and materials is array and textures is array)) raise error("vrm 0: invalid material properties")
    let changed = any([for (entry in properties) entry.shader == "VRM/MToon"])
    let invalid = if (len(properties) > len(materials)) raise error("vrm 0: material index is out of bounds")
    let revised = [for (i, material in materials)
        if (i < len(properties)^ and properties[i].shader == "VRM/MToon") projected(material,properties[i],properties,textures)^ else material]
    let used = if (json.extensionsUsed == null) [] else json.extensionsUsed
    let checked_used = if (not (used is array)) raise error("vrm 0: invalid extension list")
    let next = if (not changed) document else glb.replace_json(document,{*:json,materials:revised,
        extensionsUsed:if (contains(used,"VRMC_materials_mtoon")^) used else [*used,"VRMC_materials_mtoon"]})^;
    {document:next,changed:changed}
}

// Texture transforms cannot address the scene graph; validate their known fields
// before allowing them through a version conversion's opaque-data check.
pub fn texture_transform(mapping) map^ {
    if (not (mapping is map)) raise error("vrm 0: invalid texture transform") else {
        let keys = [for (key,item in mapping) string(key)^]
        let offset = if (contains(keys,"offset")^) mapping.offset else [0,0]
        let scale = if (contains(keys,"scale")^) mapping.scale else [1,1]
        let rotation = if (contains(keys,"rotation")^) mapping.rotation else 0
        let coord = if (contains(keys,"texCoord")^) mapping.texCoord else 0
        let checked = if (any([for (key in keys) not contains(["offset","scale","rotation","texCoord"],key)^]) or
            not t.texture_transform_valid(mapping)^) raise error("vrm 0: invalid texture transform");
        {offset:offset,scale:scale,rotation:rotation,texCoord:coord}
    }
}

// Legacy MToon uses UV0 and one shared, unrotated transform for all maps.
fn legacy_texture(info, present, textures, normal=false) any^ {
    if (not present) null else if (not (info is map)) raise error("vrm 0: invalid MToon texture") else {
        let keys = [for (key,item in info) string(key)^]
        let allowed = if (normal) ["index","texCoord","scale","extensions"] else ["index","texCoord","extensions"]
        let checked = if (any([for (key in keys) not contains(allowed,key)^]) or
            (contains(keys,"texCoord")^ and info.texCoord != 0) or
            (normal and contains(keys,"scale")^ and not t.numeric(info.scale)^))
            raise error("vrm 0: unsupported MToon texture coordinates or properties")
        let extensions = if (contains(keys,"extensions")^) info.extensions else {}
        let checked_extensions = if (not (extensions is map) or any([for (key,item in extensions)
            string(key)^ != "KHR_texture_transform"])) raise error("vrm 0: unsupported MToon texture extensions")
        let ext_keys = [for (key,item in extensions) string(key)^]
        let mapping = if (contains(ext_keys,"KHR_texture_transform")^) texture_transform(extensions.KHR_texture_transform)^
            else {offset:[0,0],scale:[1,1],rotation:0,texCoord:0}
        let representable = if (mapping.rotation != 0 or mapping.texCoord != 0)
            raise error("vrm 0: unsupported MToon texture coordinates or rotation")
        let resolved = texture(info.index,null,textures)^;
        if (resolved == null) raise error("vrm 0: invalid MToon texture index") else {index:info.index,transform:mapping}
    }
}

// Invert supported 1.0 factors and UV0 texture references into legacy MToon.
pub fn unproject(material: map, gltf_textures: array) map^ {
    let toon = material.extensions.VRMC_materials_mtoon
    let checked = if (not (toon is map and toon.specVersion == "1.0")) raise error("vrm 0: expected MToon 1.0")
    let fields = [for (key,item in toon) string(key)^]
    let allowed = ["specVersion","transparentWithZWrite","renderQueueOffsetNumber","shadeColorFactor",
        "shadingShiftFactor","shadingToonyFactor","giEqualizationFactor","matcapFactor","parametricRimColorFactor",
        "rimLightingMixFactor","parametricRimFresnelPowerFactor","parametricRimLiftFactor","outlineWidthMode",
        "outlineWidthFactor","outlineColorFactor","outlineLightingMixFactor","uvAnimationScrollXSpeedFactor",
        "uvAnimationScrollYSpeedFactor","uvAnimationRotationSpeedFactor","shadeMultiplyTexture",
        "matcapTexture","rimMultiplyTexture","outlineWidthMultiplyTexture","uvAnimationMaskTexture"]
    let unknown = [for (field in fields where not contains(allowed,field)^) field]
    let pbr = if (material.pbrMetallicRoughness == null) {} else material.pbrMetallicRoughness
    let checked_profile = if (len(unknown) > 0 or not (pbr is map) or pbr.metallicRoughnessTexture != null or
        material.occlusionTexture != null or (toon.matcapFactor != null and toon.matcapFactor != [1,1,1]))
        raise error("vrm 0: unsupported textured or extended MToon conversion")
    let pbr_keys = [for (key,item in pbr) string(key)^]
    let material_keys = [for (key,item in material) string(key)^]
    let texture_specs = [{info:pbr.baseColorTexture,present:contains(pbr_keys,"baseColorTexture")^,key:"_MainTex"},
        {info:toon.shadeMultiplyTexture,present:contains(fields,"shadeMultiplyTexture")^,key:"_ShadeTexture"},
        {info:toon.matcapTexture,present:contains(fields,"matcapTexture")^,key:"_SphereAdd"},
        {info:toon.rimMultiplyTexture,present:contains(fields,"rimMultiplyTexture")^,key:"_RimTexture"},
        {info:toon.outlineWidthMultiplyTexture,present:contains(fields,"outlineWidthMultiplyTexture")^,key:"_OutlineWidthTexture"},
        {info:toon.uvAnimationMaskTexture,present:contains(fields,"uvAnimationMaskTexture")^,key:"_UvAnimMaskTexture"},
        {info:material.normalTexture,present:contains(material_keys,"normalTexture")^,key:"_BumpMap",normal:true},
        {info:material.emissiveTexture,present:contains(material_keys,"emissiveTexture")^,key:"_EmissionMap"}]
    let texture_values = [for (spec in texture_specs, let texture = legacy_texture(spec.info,spec.present,gltf_textures,spec.normal == true)^
        where texture != null) {key:spec.key,index:texture.index,transform:texture.transform}]
    let mapping = if (len(texture_values) == 0) null else texture_values[0].transform
    let shared = if (any([for (entry in texture_values) entry.transform != mapping]))
        raise error("vrm 0: MToon texture transforms must match")
    let legacy_transform = if (mapping == null) null else [mapping.offset[0],
        1-mapping.offset[1]-mapping.scale[1],mapping.scale[0],mapping.scale[1]]
    let normal_scale = if (material.normalTexture is map and material.normalTexture.scale != null) material.normalTexture.scale else 1
    let base = if (pbr.baseColorFactor == null) [1,1,1,1] else pbr.baseColorFactor
    let shade = if (toon.shadeColorFactor == null) [1,1,1] else toon.shadeColorFactor
    let rim = if (toon.parametricRimColorFactor == null) [0,0,0] else toon.parametricRimColorFactor
    let outline_color = if (toon.outlineColorFactor == null) [0,0,0] else toon.outlineColorFactor
    let emission = if (material.emissiveFactor == null) [0,0,0] else material.emissiveFactor
    let vectors = [shade,rim,outline_color,emission]
    let checked_vectors = if (not t.vector(base,4)^ or any([for (vector in vectors) not t.vector(vector,3)^]))
        raise error("vrm 0: invalid MToon color")
    let colors = [for (vector in vectors) gamma([*vector,1],true,1.0/2.2)^]
    let old_base = gamma(base,true,1.0/2.2)^
    let shift = value(toon,"shadingShiftFactor",0), toony = value(toon,"shadingToonyFactor",0.9)
    let old_shift = toony-1-shift
    let midpoint = (old_shift+1)/2
    // At the endpoint every legacy toony value projects to one; choose a canonical value.
    let old_toony = if (midpoint == 1) 0 else (toony-midpoint)/(1-midpoint)
    let checked_shading = if (not t.numeric(old_shift)^ or old_shift < -1 or old_shift > 1 or
        not t.numeric(old_toony)^ or old_toony < -0.000000001 or old_toony > 1.000000001 or
        (midpoint == 1 and abs(toony-1) > 0.000000001))
        raise error("vrm 0: MToon shading cannot be represented")
    let alpha = if (material.alphaMode == null) "OPAQUE" else material.alphaMode
    let depth = if (toon.transparentWithZWrite == null) false else toon.transparentWithZWrite
    let queue = if (toon.renderQueueOffsetNumber == null) 0 else toon.renderQueueOffsetNumber
    let mode = value(toon,"outlineWidthMode","none")
    let mix = value(toon,"outlineLightingMixFactor",1)
    let cutoff = if (material.alphaCutoff == null) 0.5 else material.alphaCutoff
    let checked_options = if (not contains(["OPAQUE","MASK","BLEND"],alpha)^ or not (depth is bool) or queue != 0 or
        (alpha != "BLEND" and depth) or not contains(["none","worldCoordinates","screenCoordinates"],mode)^ or
        not t.numeric(cutoff)^ or cutoff < 0 or cutoff > 1 or
        (material.doubleSided != null and not (material.doubleSided is bool)))
        raise error("vrm 0: unsupported MToon alpha, queue or outline")
    let floats = {'_ShadeShift':old_shift,'_ShadeToony':max(0,min(1,old_toony)),
        '_IndirectLightIntensity':1-value(toon,"giEqualizationFactor",0.9),
        '_RimLightingMix':value(toon,"rimLightingMixFactor",1),
        '_RimFresnelPower':value(toon,"parametricRimFresnelPowerFactor",5),
        '_RimLift':value(toon,"parametricRimLiftFactor",0),
        '_OutlineWidthMode':if (mode == "none") 0 else if (mode == "worldCoordinates") 1 else 2,
        '_OutlineWidth':100*value(toon,"outlineWidthFactor",0),
        '_OutlineColorMode':if (mix == 0) 0 else 1,'_OutlineLightingMix':mix,
        '_UvAnimScrollX':value(toon,"uvAnimationScrollXSpeedFactor",0),
        '_UvAnimScrollY':0-value(toon,"uvAnimationScrollYSpeedFactor",0),
        '_UvAnimRotation':value(toon,"uvAnimationRotationSpeedFactor",0),
        '_CullMode':if (material.doubleSided == true) 0 else 2,'_Cutoff':cutoff,
        '_ZWrite':if (alpha == "BLEND") (if (depth) 1 else 0) else 1,'_BumpScale':normal_scale}
    let keywords = {*:(if (alpha == "BLEND") {'_ALPHABLEND_ON':true} else {}),
        *:(if (alpha == "MASK") {'_ALPHATEST_ON':true} else {})};
    {shader:"VRM/MToon",*:(if (material.name == null) {} else {name:material.name}),
        *:(if (alpha == "BLEND") {renderQueue:3000} else {}),floatProperties:floats,
        textureProperties:map([for (entry in texture_values) (entry.key,entry.index)]),
        vectorProperties:{'_Color':old_base,'_ShadeColor':colors[0],'_RimColor':colors[1],
            '_OutlineColor':colors[2],'_EmissionColor':colors[3],
            *:(if (legacy_transform == null) {} else {'_MainTex':legacy_transform})},keywordMap:keywords}
}
