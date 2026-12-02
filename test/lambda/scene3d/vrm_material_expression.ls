// D9.3.4: VRM material expressions accumulate linear differences from source factors.
import vrm: lambda.scene.vrm
fn near(a,b) bool^ => len(a) == len(b) and all([for (i in 0 to len(a)^ - 1) abs(a[i]-b[i]) < 0.000001])
let material = {pbrMetallicRoughness:{baseColorFactor:[0.2,0.4,0.6,0.8]},emissiveFactor:[0.1,0.2,0.3]}
let specs = {preset:{happy:{materialColorBinds:[{material:0,type:"color",targetValue:[1,0,0,0.4]},
        {material:0,type:"emissionColor",targetValue:[0.5,0.6,0.7,1]}]},
    sad:{materialColorBinds:[{material:0,type:"color",targetValue:[0,1,0.6,1]}]}}}
fn doc(expressions, materials) element => <'glb-document' json:{materials:materials,
    extensions:{VRMC_vrm:{expressions:expressions}}}>
let document = doc(specs,[material])
let mixed = vrm.expression_material_colors(document,{happy:0.5,sad:0.25})^
let reset = vrm.expression_material_colors(document,{happy:0,sad:0})^;
[len(mixed) == 2, mixed[0].type == "color", near(mixed[0].value,[0.55,0.35,0.3,0.65])^,
 mixed[1].type == "emissionColor", near(mixed[1].value,[0.3,0.4,0.5])^,
 near(reset[0].value,[0.2,0.4,0.6,0.8])^];
let defaults = doc({preset:{happy:{materialColorBinds:[{material:0,type:"color",targetValue:[0,0,0,0]}]}}},[{}])
let default_color = vrm.expression_material_colors(defaults,{happy:0.5})^;
near(default_color[0].value,[0.5,0.5,0.5,0.5])^;
let bad_index = vrm.expression_material_colors(doc({preset:{happy:{materialColorBinds:[{material:3,
    type:"color",targetValue:[1,1,1,1]}]}}},[material]),{}) ^ {^.message}
let bad_type = vrm.expression_material_colors(doc({preset:{happy:{materialColorBinds:[{material:0,
    type:"shadeColor",targetValue:[1,1,1,1]}]}}},[material]),{}) ^ {^.message};
[contains(bad_index,"binding"),contains(bad_type,"requires an MToon material")]
;
let overrides = doc({preset:{happy:{overrideBlink:"blend",materialColorBinds:[{material:0,
        type:"color",targetValue:[1,0,0,1]}]},blink:{isBinary:true,materialColorBinds:[{material:0,
        type:"color",targetValue:[0,1,0,1]}]}}},[{}])
let blended = vrm.expression_material_colors(overrides,{happy:0.5,blink:1})^
let unsuppressed = vrm.expression_material_colors(overrides,{happy:0,blink:1})^;
[near(blended[0].value,[1,0.5,0.5,1])^,near(unsuppressed[0].value,[0,1,0,1])^]
;
let avatar = vrm.load("test/scene3d/assets/vrm/avatar.vrm",{id:"avatar"})^
let json = avatar.document.json
let source = json.extensions.VRMC_vrm
let revised = {*:avatar,document:<'glb-document' json:{*:json,extensions:{*:json.extensions,
    VRMC_vrm:{*:source,expressions:{preset:{happy:{materialColorBinds:[{material:1,
        type:"color",targetValue:[1,0,0,1]}]}}}}}} >}
let applied = vrm.expression_material_updates(revised,{happy:1})^
let restored = vrm.expression_material_updates(revised,{happy:0})^;
[len(applied) == 1,applied[0].id == "avatar-asset-material-2",applied[0].value == "#ff0000",
 restored[0].value == "#3fe795", applied[0].opacity == 1];
let unsupported_emission = {*:avatar,document:<'glb-document' json:{*:json,extensions:{*:json.extensions,
    VRMC_vrm:{*:source,expressions:{preset:{happy:{materialColorBinds:[{material:1,
        type:"emissionColor",targetValue:[1,0,0,1]}]}}}}}} >}
let bad_projection = vrm.expression_material_updates(unsupported_emission,{happy:1}) ^ {^.message};
contains(bad_projection,"unsupported by the renderer")
;
let mesh_nodes = [for (i in 0 to len(json.nodes)^ - 1 where json.nodes[i].mesh != null) i]
let mixed_avatar = {*:avatar,document:<'glb-document' json:{*:json,extensions:{*:json.extensions,
    VRMC_vrm:{*:source,expressions:{preset:{happy:{materialColorBinds:[{material:1,
        type:"color",targetValue:[1,0,0,1]}],morphTargetBinds:[{node:mesh_nodes[0],index:0,weight:0.8}]}}}}}} >}
let both = vrm.expression_updates(mixed_avatar,{happy:0.5})^;
[len(both.morphs) > 0,abs(both.morphs[0].weights[0]-0.4) < 0.000001,
 len(both.materials) == 1,both.materials[0].id == "avatar-asset-material-2"]
;
let half = vrm.expression_material_updates(revised,{happy:0.5})^;
[len(half) == 1,half[0].value == "#c0aa6c"]
;
let gaze_avatar = {*:avatar,document:<'glb-document' json:{*:json,extensions:{*:json.extensions,
    VRMC_vrm:{*:source,lookAt:{type:"expression"},expressions:{preset:{lookLeft:{
        materialColorBinds:[{material:1,type:"color",targetValue:[1,0,0,1]}],
        textureTransformBinds:[{material:0,offset:[0.2,0],scale:[1,1]}],
        morphTargetBinds:[{node:mesh_nodes[0],index:0,weight:0.8}]}}}}}} >}
let gazed = vrm.look_at_updates(gaze_avatar,{},45,0)^;
[len(gazed.morphs) > 0,abs(gazed.morphs[0].weights[0]-0.4) < 0.000001,
 len(gazed.materials) == 1,len(gazed.textures) == 1,abs(gazed.textures[0].value[2]-0.1) < 0.000001]
;
let toon = vrm.load("test/scene3d/assets/vrm/avatar-mtoon-expression.vrm",{id:"toon"})^
let shade_full = vrm.expression_material_updates(toon,{happy:1})^
let shade_rest = vrm.expression_material_updates(toon,{happy:0})^
let shade_half = vrm.expression_material_colors(toon.document,{happy:0.5})^;
[len(shade_full) == 1,shade_full[0].attribute == "mtoon-shade",shade_full[0].value == "#ff0000",
 shade_rest[0].value == "#3f7ce7",near(shade_half[0].value,[0.525,0.1,0.4])^]
;
let edit_color = vrm.edit_expression_material_binding(toon,"preset","happy","color",0,{targetValue:[0,1,0,1]})^
let edited_color_values = vrm.expression_material_updates({*:toon,document:edit_color},{happy:1})^
let invalid_color = vrm.edit_expression_material_binding(toon,"preset","happy","color",0,{targetValue:[1,0]}) ^ {^.message}
let unsafe_color = vrm.edit_expression_material_binding(toon,"preset","happy","color",0,{material:999}) ^ {^.message}
let missing_color = vrm.edit_expression_material_binding(toon,"preset","happy","color",99,{targetValue:[1,1,1,1]}) ^ {^.message};
[edited_color_values[0].value == "#00ff00",toon.document.json.extensions.VRMC_vrm.expressions.preset.happy.materialColorBinds[0].targetValue == [1,0,0,1],
 content(edit_color)^ == content(toon.document)^,contains(invalid_color,"invalid"),contains(unsafe_color,"unsupported"),contains(missing_color,"binding")]
