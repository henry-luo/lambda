// D9.3.4: texture expressions retain each map's source UV rotation and factors.
import vrm: lambda.scene.vrm
import glb: lambda.scene.glb
fn near(a,b) bool^ => len(a) == len(b) and all([for (i in 0 to len(a)^ - 1) abs(a[i]-b[i]) < 0.000001])
let avatar = vrm.load("test/scene3d/assets/vrm/avatar.vrm",{id:"avatar"})^
let json = avatar.document.json
let source = json.extensions.VRMC_vrm
fn with_expressions(spec) map => {*:avatar,document:<'glb-document' json:{*:json,extensions:{*:json.extensions,
    VRMC_vrm:{*:source,expressions:spec}}}>}
let binding = {material:0,scale:[2,0.5],offset:[0.25,0.1]}
let loaded = with_expressions({preset:{happy:{textureTransformBinds:[binding]}}})
let half = vrm.expression_texture_updates(loaded,{happy:0.5})^
let rest = vrm.expression_texture_updates(loaded,{happy:0})^
let combined = vrm.expression_updates(loaded,{happy:0.5})^;
[len(half) == 1,near(half[0].value,[1.5,0,0.125,0,0.75,0.2])^,
 near(rest[0].value,[1,0,0,0,1,0])^,len(combined.textures) == 1];
let scene = <scene <resources <material id:"m",'gltf-material':0,texture:"t">
    <texture id:"t",'uv-transform':[0,2,-1.9,0,0,0.8],
        'gltf-uv-scale':[0,2], 'gltf-uv-offset':[0.1,0.2], 'gltf-uv-rotation':1.5707963267948966>>>
let transformed = {*:loaded,scene:scene,document:<'glb-document' json:{materials:[{}],extensions:{VRMC_vrm:{
    expressions:{preset:{happy:{textureTransformBinds:[{material:0,scale:[1,1],offset:[0.3,0.4]}]}}}}}} >}
let target = vrm.expression_texture_updates(transformed,{happy:1})^
let original = vrm.expression_texture_updates(transformed,{happy:0})^;
[near(target[0].value,[0,1,-0.7,-1,0,0.6])^,near(original[0].value,[0,2,-1.9,0,0,0.8])^];
let no_factors = {*:transformed,scene:<scene <resources <material id:"m",'gltf-material':0,texture:"t">
    <texture id:"t",'uv-transform':[1,0,0,0,1,0]>>>}
let missing = vrm.expression_texture_updates(no_factors,{happy:1}) ^ {^.message}
let invalid = vrm.expression_texture_updates(with_expressions({preset:{happy:{textureTransformBinds:[
    {material:0,scale:[1]}]}}}),{}) ^ {^.message};
[contains(missing,"missing source"),contains(invalid,"invalid texture")]
;
let toon = vrm.load("test/scene3d/assets/vrm/avatar-mtoon-texture.vrm",{id:"toon"})^
let toon_json = toon.document.json
let toon_ext = toon_json.extensions.VRMC_vrm
let toon_expr = {*:toon,document:<'glb-document' json:{*:toon_json,extensions:{*:toon_json.extensions,
    VRMC_vrm:{*:toon_ext,expressions:{preset:{happy:{textureTransformBinds:[binding]}}}}}}>}
let toon_updates = vrm.expression_texture_updates(toon_expr,{happy:0})^
let shade = [for (update in toon_updates where contains(update.id,"texture-2")^) update]
let shift = [for (update in toon_updates where contains(update.id,"texture-3")^) update];
[len(toon_updates) == 3,len(shade) == 1,len(shift) == 1,
 near(shade[0].value,[1,0,0.25,0,1,0])^,near(shift[0].value,[1,0,0,0,1,0])^]
;
let edited_texture = vrm.edit_expression_material_binding(loaded,"preset","happy","texture",0,{scale:[3,2],offset:[0.4,0.6]})^
let edited_values = vrm.expression_texture_updates({*:loaded,document:edited_texture},{happy:1})^
let invalid_texture = vrm.edit_expression_material_binding(loaded,"preset","happy","texture",0,{scale:[1]}) ^ {^.message}
let invalid_kind = vrm.edit_expression_material_binding(loaded,"preset","happy","roughness",0,{scale:[1,1]}) ^ {^.message};
[len(edited_values) == 1,near(edited_values[0].value,[3,0,0.4,0,2,-1.6])^,
 loaded.document.json.extensions.VRMC_vrm.expressions.preset.happy.textureTransformBinds[0].scale == [2,0.5],
 contains(invalid_texture,"invalid"),contains(invalid_kind,"kind")]
;
// MatCap UVs are generated from view space and are excluded from expression UV transforms.
let cap_scene = <scene <resources <material id:"m",'gltf-material':0,mtoon:true,
    'mtoon-matcap-texture':"cap",'mtoon-rim-texture':"rim",'mtoon-outline-texture':"outline">
    <texture id:"cap"> <texture id:"rim"> <texture id:"outline">>>
let cap_updates = vrm.expression_texture_updates({*:transformed,scene:cap_scene},{happy:1})^;
[len(cap_updates)==2,cap_updates[0].id=="rim",cap_updates[1].id=="outline"]
;
// Retargeting an existing texture keeps its transform and the underlying binary.
let texture_doc = glb.replace_json(toon.document,{*:toon_json,textures:[*toon_json.textures,toon_json.textures[0]]})^
let before_info = texture_doc.json.materials[0].extensions.VRMC_materials_mtoon.shadeMultiplyTexture
let texture_edit = vrm.edit_mtoon_texture(texture_doc,0,"shadeMultiplyTexture",1)^
let after_info = texture_edit.json.materials[0].extensions.VRMC_materials_mtoon.shadeMultiplyTexture
let bad_index = vrm.edit_mtoon_texture(texture_doc,0,"shadeMultiplyTexture",2) ^ {^.message}
let bad_field = vrm.edit_mtoon_texture(texture_doc,0,"unrecognizedTexture",0) ^ {^.message}
let missing_info = vrm.edit_mtoon_texture(texture_doc,0,"rimMultiplyTexture",0) ^ {^.message};
[after_info.index==1,after_info.extensions==before_info.extensions,before_info.index==0,
 content(texture_edit)^==content(texture_doc)^,contains(bad_index,"invalid"),contains(bad_field,"invalid"),contains(missing_info,"missing")]
