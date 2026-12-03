// D9.3.4: source profiles retain glTF identities and validate spring relationships.
import vrm: lambda.scene.vrm
import glb: lambda.scene.glb
fn document(extension) element => <'glb-document' json:{nodes:[{children:[1,4]},{children:[2]},
    {children:[3]},{},{}],extensions:{VRMC_springBone:extension}}>
let extension = {specVersion:"1.0",colliders:[{node:0,shape:{sphere:{}}},
    {node:4,shape:{capsule:{offset:[1,0,0],tail:[0,2,0],radius:0.2}}}],
    colliderGroups:[{name:"body",colliders:[0,1]}],springs:[{name:"hair",center:0,
    joints:[{node:0,stiffness:2},{node:2},{node:3}],colliderGroups:[0]}]}
let result = vrm.spring_profile(document(extension))^;
[result.colliders[0].offset == [0,0,0], result.colliders[0].radius == 0,
 result.colliders[1].tail == [0,2,0], result.springs[0].joints[0].settings.stiffness == 2,
 result.springs[0].joints[1].settings.dragForce == 0.5,
 result.springs[0].joints[1].settings.gravityDir == [0,-1,0], result.springs[0].center == 0];
let no_spring = vrm.spring_profile(<'glb-document' json:{nodes:[{}]}>)^
let empty = vrm.spring_profile(<'glb-document' json:{extensions:{VRMC_springBone:{specVersion:"1.0"}}}>)^
let single = vrm.spring_profile(document({specVersion:"1.0",springs:[{joints:[{node:0}]}]}))^;
[no_spring == null, len(empty.springs) == 0, len(single.springs[0].joints) == 1];
let bad_version = vrm.spring_profile(document({*:extension,specVersion:"0.9"})) ^ {^.message}
let bad_node = vrm.spring_profile(document({*:extension,springs:[{joints:[{node:7}]}]})) ^ {^.message}
let bad_ancestry = vrm.spring_profile(document({*:extension,springs:[{joints:[{node:2},{node:4}]}]})) ^ {^.message}
let bad_collider = vrm.spring_profile(document({*:extension,colliders:[{node:0,shape:{sphere:{},capsule:{}}}]})) ^ {^.message}
let bad_group = vrm.spring_profile(document({*:extension,colliderGroups:[{colliders:[2]}]})) ^ {^.message}
let bad_center = vrm.spring_profile(document({*:extension,springs:[{center:4,joints:[{node:1}]}]})) ^ {^.message};
[contains(bad_version,"1.0"),contains(bad_node,"joints"),contains(bad_ancestry,"ancestry"),
 contains(bad_collider,"collider"),contains(bad_group,"indices"),contains(bad_center,"center")];
let overlap = vrm.spring_profile(document({specVersion:"1.0",springs:[
    {joints:[{node:0},{node:2}]},{joints:[{node:1},{node:3}]}]})) ^ {^.message}
let bad_extension = vrm.spring_profile(document({*:extension,colliders:[{node:0,
    shape:{sphere:{}},extensions:{other:{}}}]})) ^ {^.message};
[contains(overlap,"overlapping"),contains(bad_extension,"unsupported")]
;
let transform = [1,0,0,0, 0,1,0,0, 0,0,1,0, 2,3,4,1]
let resolved = vrm.spring_world_colliders(result,0,[transform,null,null,null,transform])^
let missing_matrix = vrm.spring_world_colliders(result,0,[transform]) ^ {^.message};
[resolved[0].center == [2,3,4],resolved[1].center == [3,3,4],
 resolved[1].tail == [2,5,4],resolved[1].radius == 0.2,contains(missing_matrix,"matrix")]
;
let base = vrm.read_document("test/scene3d/assets/vrm/avatar.vrm")^
let roles = vrm.humanoid_nodes(base)^
let authored = {specVersion:"1.0",springs:[{name:"chain",joints:[{node:roles.hips},
    {node:roles.head,hitRadius:0.01}]}]}
let retained = <'glb-document' json:{*:base.json,extensions:{*:base.json.extensions,
    VRMC_springBone:authored}}, *content(base)>
let reopened = vrm.parse_document(glb.write_document(retained)^)^
let read_profile = vrm.spring_profile(reopened)^;
[read_profile.springs[0].joints[0].node == roles.hips,
 read_profile.springs[0].joints[1].node == roles.head,
 read_profile.springs[0].joints[1].settings.hitRadius == 0.01,
 content(reopened)[0].data == content(base)[0].data]
;
let changed = vrm.edit_spring_joint(retained,0,0,{stiffness:3,gravityDir:[1,0,0],gravityPower:2})^
let saved = vrm.parse_document(vrm.write_document(changed)^)^
let changed_profile = vrm.spring_profile(saved)^
let bad_setting = vrm.edit_spring_joint(retained,0,0,{dragForce:2}) ^ {^.message}
let bad_joint = vrm.edit_spring_joint(retained,0,5,{stiffness:3}) ^ {^.message}
let bad_field = vrm.edit_spring_joint(retained,0,0,{node:3}) ^ {^.message};
[changed_profile.springs[0].joints[0].node == roles.hips,
 changed_profile.springs[0].joints[0].settings.stiffness == 3,
 changed_profile.springs[0].joints[0].settings.gravityDir == [1,0,0],
 retained.json.extensions.VRMC_springBone.springs[0].joints[0].stiffness == null,
 content(saved)[0].data == content(retained)[0].data,
 contains(bad_setting,"invalid"),contains(bad_joint,"index"),contains(bad_field,"unsupported")]
;
fn retained_spring(source) element^ => glb.replace_json(base,{*:base.json,extensions:{*:base.json.extensions,VRMC_springBone:source}})^
let bad_collider_source = vrm.write_document(retained_spring({specVersion:"1.0",colliders:[{node:999,shape:{sphere:{}}}]})^) ^ {^.message}
let bad_group_source = vrm.write_document(retained_spring({specVersion:"1.0",colliders:[{node:0,shape:{sphere:{}}}],
    colliderGroups:[{colliders:[1]}]})^) ^ {^.message}
let bad_joint_source = vrm.write_document(retained_spring({specVersion:"1.0",springs:[{joints:[{node:999}]}]})^) ^ {^.message}
let bad_group_ref = vrm.write_document(retained_spring({specVersion:"1.0",springs:[{joints:[{node:0}],colliderGroups:[0]}]})^) ^ {^.message}
let broad = retained_spring({specVersion:"1.0",extensions:{EXAMPLE:{kept:true}},springs:[{
    center:roles.rightFoot,joints:[{node:roles.hips},{node:roles.head}]}]})^
let bad_center_ancestry = vrm.write_document(broad) ^ {^.message}
let broad_valid = retained_spring({specVersion:"1.0",extensions:{EXAMPLE:{kept:true}},springs:[{
    center:roles.hips,joints:[{node:roles.hips},{node:roles.head}]}]})^
let broad_saved = vrm.parse_document(vrm.write_document(broad_valid)^)^;
[contains(bad_collider_source,"collider node"),contains(bad_group_source,"collider group index"),
 contains(bad_joint_source,"spring joint"),contains(bad_group_ref,"collider group index"),
 contains(bad_center_ancestry,"center ancestry"),broad_saved.json.extensions.VRMC_springBone.extensions.EXAMPLE.kept,
 broad_saved.json.extensions.VRMC_springBone.springs[0].center == roles.hips]
;
let invalid_spring_parameters = [{dragForce:2},{dragForce:null},{hitRadius:-1},{stiffness:-1},
    {gravityPower:-1},{gravityDir:[0,1]},{gravityDir:null}]
let invalid_joint_results = [for (parameter in invalid_spring_parameters,
    let source = {specVersion:"1.0",springs:[{joints:[{node:roles.hips,*:parameter}]}]},
    let result = vrm.write_document(retained_spring(source)^) ^ {^.message}) contains(result,"joint parameters")]
let invalid_shapes = [{},{sphere:{},capsule:{}},{sphere:{radius:-1}},
    {capsule:{tail:[0,1]}},{sphere:{offset:null}},{sphere:null}]
let invalid_shape_results = [for (shape in invalid_shapes,
    let source = {specVersion:"1.0",colliders:[{node:roles.hips,shape:shape}]},
    let result = vrm.write_document(retained_spring(source)^) ^ {^.message}) contains(result,"collider shape")]
let extended_shape = retained_spring({specVersion:"1.0",colliders:[{node:roles.hips,
    shape:{sphere:{radius:0.1,extras:{keep:true}},extensions:{EXAMPLE:{value:1}}}}],
    springs:[{joints:[{node:roles.hips,extensions:{EXAMPLE:{value:2}}}]}]})^
let extended_saved = vrm.parse_document(vrm.write_document(extended_shape)^)^;
[all(invalid_joint_results),all(invalid_shape_results),
 extended_saved.json.extensions.VRMC_springBone.colliders[0].shape.extensions.EXAMPLE.value == 1,
 extended_saved.json.extensions.VRMC_springBone.springs[0].joints[0].extensions.EXAMPLE.value == 2]
;
let invalid_spring_envelopes = [null,{}, {specVersion:1},{specVersion:"1.0",colliders:null},
    {specVersion:"1.0",springs:[]},{specVersion:"1.0",colliderGroups:null}]
let invalid_spring_envelope_results = [for (extension in invalid_spring_envelopes,
    let result = vrm.write_document(retained_spring(extension)^) ^ {^.message}) contains(result,"spring")]
let future_spring = retained_spring({specVersion:"2.0",future:{kept:true}})^
let future_spring_saved = vrm.parse_document(vrm.write_document(future_spring)^)^;
[all(invalid_spring_envelope_results),future_spring_saved.json.extensions.VRMC_springBone.future.kept]
;
let invalid_paths = [
    {specVersion:"1.0",springs:[{joints:[{node:roles.head},{node:roles.rightFoot}]}]},
    {specVersion:"1.0",springs:[{joints:[{node:roles.hips},{node:roles.hips}]}]},
    {specVersion:"1.0",springs:[{center:roles.hips,joints:[{node:roles.head}]},
        {joints:[{node:roles.hips}]}]}]
let invalid_path_results = [for (source in invalid_paths,
    let result = vrm.write_document(retained_spring(source)^) ^ {^.message}) contains(result,"ancestry")];
all(invalid_path_results)
;
let invalid_fields = [
    {specVersion:"1.0",springs:[{name:null,joints:[{node:roles.hips}]}]},
    {specVersion:"1.0",springs:[{center:null,joints:[{node:roles.hips}]}]},
    {specVersion:"1.0",springs:[{colliderGroups:null,joints:[{node:roles.hips}]}]},
    {specVersion:"1.0",colliders:[{node:roles.hips,shape:{sphere:{}}}],
        colliderGroups:[{name:null,colliders:[0]}]}]
let invalid_field_results = [for (source in invalid_fields,
    let result = vrm.write_document(retained_spring(source)^) ^ {^.message}) contains(result,"vrm references")];
all(invalid_field_results)
;
let collider_source = retained_spring({specVersion:"1.0",colliders:[
    {node:roles.hips,shape:{sphere:{radius:0.1,extras:{kept:true}}}},
    {node:roles.head,shape:{capsule:{radius:0.2,tail:[0,1,0]}}}]})^
let collider_edit = vrm.edit_spring_collider(collider_source,0,{radius:0.3,offset:[1,2,3]})^
let capsule_edit = vrm.edit_spring_collider(collider_edit,1,{tail:[0,2,0]})^
let collider_saved = vrm.parse_document(vrm.write_document(capsule_edit)^)^
let collider_profile = vrm.spring_profile(collider_saved)^
let invalid_radius = vrm.edit_spring_collider(collider_source,0,{radius:-1}) ^ {^.message}
let invalid_offset = vrm.edit_spring_collider(collider_source,0,{offset:[1,2]}) ^ {^.message}
let invalid_shape_field = vrm.edit_spring_collider(collider_source,0,{tail:[0,1,0]}) ^ {^.message}
let missing_collider = vrm.edit_spring_collider(collider_source,5,{radius:1}) ^ {^.message};
[collider_profile.colliders[0].offset == [1,2,3],collider_profile.colliders[0].radius == 0.3,
 collider_profile.colliders[1].tail == [0,2,0],collider_saved.json.extensions.VRMC_springBone.colliders[0].shape.sphere.extras.kept,
 collider_source.json.extensions.VRMC_springBone.colliders[0].shape.sphere.radius == 0.1,
 content(collider_saved)^ == content(base)^,contains(invalid_radius,"invalid"),contains(invalid_offset,"invalid"),
 contains(invalid_shape_field,"unsupported"),contains(missing_collider,"index")]
