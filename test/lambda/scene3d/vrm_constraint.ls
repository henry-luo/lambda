// D9.3.4/S12.1.1v5: constraints calculate rotations from source identities and rest poses.
import vrm: lambda.scene.vrm
import glb: lambda.scene.glb
import t: lambda.scene.transform
fn near(a,b) bool^ => len(a) == len(b) and all([for (i in 0 to len(a)^ - 1) abs(a[i]-b[i]) < 0.000001])
let src_rest = t.quaternion_axis_angle([1,0,0],0.4)
let src_current = t.quaternion_multiply(t.quaternion_axis_angle([1,0,0],1),t.quaternion_axis_angle([0,1,0],0.5))
let dst_rest = t.quaternion_axis_angle([0,0,1],0.2)
let parent = t.quaternion_axis_angle([0,1,0],0.3)
let frame = {srcRest:src_rest,srcRotation:src_current,dstRest:dst_rest,parentWorld:parent,
    srcPosition:[2,1,3],dstPosition:[0,0,0]}
let rotate = vrm.constraint_rotation({kind:"rotation",weight:0.5},frame)^
let roll = vrm.constraint_rotation({kind:"roll",axis:"X",weight:0.5},frame)^
let aim = vrm.constraint_rotation({kind:"aim",axis:"PositiveY",weight:0.5},frame)^;
[near(rotate,[0.13315218108818463,0.13440171594361003,0.13502934633459196,0.9726118193047651])^,
 near(roll,[0.16398429487185212,0.01645331045313114,0.09846826724641843,0.9813982066195159])^,
 near(aim,[0.3137871277395974,0.03148372856638788,-0.015031579590582364,0.948852182858586])^,
 near(vrm.constraint_rotation({kind:"rotation",weight:0},frame)^,dst_rest)^];
fn ext(kind, source) map => {VRMC_node_constraint:{specVersion:"1.0",constraint:map([(kind,{source:source})])}}
let doc = <'glb-document' json:{nodes:[{extensions:ext("rotation",1)},
    {extensions:ext("rotation",2)},{}]}>
let ordered = vrm.constraint_profile(doc)^;
[len(ordered) == 2,ordered[0].node == 1,ordered[1].node == 0,
 ordered[0].weight == 1];
let cyclic = <'glb-document' json:{nodes:[{extensions:ext("rotation",1)},{extensions:ext("rotation",0)}]}>
let self = <'glb-document' json:{nodes:[{extensions:ext("rotation",0)}]}>
let bad_cycle = vrm.constraint_profile(cyclic) ^ {^.message}
let bad_self = vrm.constraint_profile(self) ^ {^.message}
let bad_direction = vrm.constraint_rotation({kind:"aim",axis:"PositiveY",weight:1},
    {*:frame,srcPosition:[0,0,0]}) ^ {^.message}
let bad_weight = vrm.constraint_rotation({kind:"rotation",weight:2},frame) ^ {^.message};
[contains(bad_cycle,"cyclic"),contains(bad_self,"source"),contains(bad_direction,"undefined"),contains(bad_weight,"invalid")]
;
let ancestral = <'glb-document' json:{nodes:[{extensions:ext("rotation",2)},
    {children:[2],extensions:ext("rotation",3)},{},{}]}>
let order_ancestral = vrm.constraint_profile(ancestral)^
let bad_axis_doc = <'glb-document' json:{nodes:[{extensions:{VRMC_node_constraint:{specVersion:"1.0",
    constraint:{aim:{source:1,aimAxis:"X"}}}}},{}]}>
let bad_axis = vrm.constraint_profile(bad_axis_doc) ^ {^.message}
let child_cycle = <'glb-document' json:{nodes:[{children:[1],extensions:ext("rotation",1)},{}]}>
let bad_child_cycle = vrm.constraint_profile(child_cycle) ^ {^.message};
[order_ancestral[0].node == 1,order_ancestral[1].node == 0,
 contains(bad_axis,"axis"),contains(bad_child_cycle,"cyclic")]
;
fn live(constraint, previous) map => {*:frame,srcRotation:if (len(previous) == 0) src_current else previous[0].rotation}
let chained = vrm.constraint_rotations(ordered,live)^;
[len(chained) == 2,chained[0].node == 1,chained[1].node == 0,
 near(chained[0].rotation,vrm.constraint_rotation(ordered[0],frame)^)^]
;
let avatar = vrm.load("test/scene3d/assets/vrm/avatar.vrm",{id:"avatar"})^
let targets = vrm.constraint_targets(avatar,[{node:avatar.humanoid.hips,rotation:[0,0,0,1]}])^
let bad_matrix_target = vrm.constraint_targets(avatar,[{node:8,rotation:[0,0,0,1]}]) ^ {^.message}
let duplicate_target = vrm.constraint_targets(avatar,[{node:2,rotation:[0,0,0,1]},
    {node:2,rotation:[0,0,0,1]}]) ^ {^.message};
[len(targets) >= 2,any([for (target in targets) contains(target.id,"rig")]),
 any([for (target in targets) contains(target.id,"asset-node")]),
 not any([for (target in targets) contains(target.id,"primitive")]),
 contains(bad_matrix_target,"matrix"),contains(duplicate_target,"duplicate")]
;
fn source_doc(kind, spec) element => <'glb-document' json:{nodes:[{rotation:parent,children:[1]},
    {rotation:dst_rest,extensions:{VRMC_node_constraint:{specVersion:"1.0",constraint:map([(kind,spec)])}}},
    {translation:[2,1,3],rotation:src_rest}]}>
let pose = map([("2",{rotation:src_current})])
let solved_rotation = vrm.solve_constraints(source_doc("rotation",{source:2,weight:0.5}),pose)^
let solved_roll = vrm.solve_constraints(source_doc("roll",{source:2,rollAxis:"X",weight:0.5}),pose)^
let solved_aim = vrm.solve_constraints(source_doc("aim",{source:2,aimAxis:"PositiveY",weight:0.5}),pose)^;
[near(solved_rotation[0].rotation,rotate)^,near(solved_roll[0].rotation,roll)^,near(solved_aim[0].rotation,aim)^];
let sheared = <'glb-document' json:{nodes:[{scale:[2,1,1],children:[1]},
    {extensions:{VRMC_node_constraint:{specVersion:"1.0",constraint:{aim:{source:2,aimAxis:"PositiveY"}}}}},
    {translation:[2,1,3]}]}>
let scaled_aim = vrm.solve_constraints(sheared)^
let expected_aim = t.quaternion_normalize([3,0,-2,1+sqrt(14)]);
near(scaled_aim[0].rotation,expected_aim)^
;
let wrong_node = vrm.solve_constraints(source_doc("rotation",{source:2}),map([("22",{rotation:src_current})])) ^ {^.message}
let wrong_field = vrm.solve_constraints(source_doc("rotation",{source:2}),map([("2",{rotate:src_current})])) ^ {^.message};
[contains(wrong_node,"pose"),contains(wrong_field,"pose")]
;
let opposite = [for (x in dst_rest) 0-x];
[near(t.quaternion_slerp(dst_rest,opposite,0.5)^,dst_rest)^,
 near(vrm.constraint_rotation({kind:"rotation",weight:1},{*:frame,srcRotation:src_rest})^,dst_rest)^]
;
let driving = t.quaternion_axis_angle([0,0,1],0.7)
let solved_chain = vrm.solve_constraints(doc,map([("2",{rotation:driving})]))^;
[solved_chain[0].node == 1,solved_chain[1].node == 0,
 near(solved_chain[0].rotation,driving)^,near(solved_chain[1].rotation,driving)^]
;
let constrained = vrm.read_document("test/scene3d/assets/vrm/avatar-motion-constraint.vrm")^
let constraint_edit = vrm.edit_node_constraint(constrained,3,{weight:0.4})^
let constraint_saved = vrm.parse_document(vrm.write_document(constraint_edit)^)^
let changed_profile = vrm.constraint_profile(constraint_saved)^
let bad_constraint_weight = vrm.edit_node_constraint(constrained,3,{weight:1.2}) ^ {^.message}
let bad_constraint_source = vrm.edit_node_constraint(constrained,3,{source:14}) ^ {^.message}
let invalid_constraint_key = vrm.edit_node_constraint(constrained,3,{aimAxis:"PositiveX"}) ^ {^.message}
let missing_constraint = vrm.edit_node_constraint(constrained,2,{weight:0.5}) ^ {^.message};
[changed_profile[0].node == 3,changed_profile[0].source == 2,changed_profile[0].weight == 0.4,
 constrained.json.nodes[3].extensions.VRMC_node_constraint.constraint.rotation.weight == null,
 contains(bad_constraint_weight,"weight"),contains(bad_constraint_source,"cyclic"),
 contains(invalid_constraint_key,"unsupported"),contains(missing_constraint,"existing")]
;
let constraint_nodes = constrained.json.nodes
let node3 = constraint_nodes[3]
let node3_ext = node3.extensions
let broken_node = {*:node3,extensions:{*:node3_ext,VRMC_node_constraint:{specVersion:"1.0",
    constraint:{rotation:{source:999}}}}}
let broken_document = glb.replace_json(constrained,{*:constrained.json,nodes:[for (i,node in constraint_nodes)
    if (i == 3) broken_node else node]})^
let bad_constraint_export = vrm.write_document(broken_document) ^ {^.message};
contains(bad_constraint_export,"constraint source")
;
let invalid_specs = [{aim:{source:2,aimAxis:"X"}}, {aim:{source:2}},
    {roll:{source:2,rollAxis:"PositiveX"}}, {roll:{source:2}},
    {rotation:{source:2,weight:2}}, {rotation:{source:2,weight:null}}]
let invalid_outputs = [for (spec in invalid_specs,
    let revised = {*:node3,extensions:{*:node3_ext,VRMC_node_constraint:{specVersion:"1.0",constraint:spec}}},
    let doc = glb.replace_json(constrained,{*:constrained.json,nodes:[for (i,node in constraint_nodes)
        if (i == 3) revised else node]})^,
    let result = vrm.write_document(doc) ^ {^.message}) contains(result,"constraint parameters")]
let ext_node = {*:node3,extensions:{*:node3_ext,VRMC_node_constraint:{specVersion:"1.0",
    constraint:{rotation:{source:2,weight:0.5,extensions:{EXAMPLE:{kept:true}}}}}}}
let ext_doc = glb.replace_json(constrained,{*:constrained.json,nodes:[for (i,node in constraint_nodes)
    if (i == 3) ext_node else node]})^
let ext_saved = vrm.parse_document(vrm.write_document(ext_doc)^)^;
[all(invalid_outputs),ext_saved.json.nodes[3].extensions.VRMC_node_constraint.constraint.rotation.extensions.EXAMPLE.kept]
;
let invalid_envelopes = [null,{}, {specVersion:1}, {specVersion:"1.0",constraint:{rotation:{source:2},aim:null}}]
let invalid_envelope_results = [for (extension in invalid_envelopes,
    let revised = {*:node3,extensions:{*:node3_ext,VRMC_node_constraint:extension}},
    let doc = glb.replace_json(constrained,{*:constrained.json,nodes:[for (i,node in constraint_nodes)
        if (i == 3) revised else node]})^,
    let result = vrm.write_document(doc) ^ {^.message}) contains(result,"constraint")]
let future_node = {*:node3,extensions:{*:node3_ext,VRMC_node_constraint:{specVersion:"2.0",future:{kept:true}}}}
let future_doc = glb.replace_json(constrained,{*:constrained.json,nodes:[for (i,node in constraint_nodes)
    if (i == 3) future_node else node]})^
let future_saved = vrm.parse_document(vrm.write_document(future_doc)^)^;
[all(invalid_envelope_results),future_saved.json.nodes[3].extensions.VRMC_node_constraint.future.kept]
