import usd: lambda.scene.usd
import stage: lambda.scene.stage
import scene: lambda.scene
import phys: lambda.physics
let dir="test/scene3d/assets/usd/"
let tile=usd.read_stage(dir++"tile.usda")^
let mesh=stage.project(tile)^
let g=mesh.geometry[0]
let changed=stage.change_fields(tile,tile.document.root,"/Tile",{visible:false,
    uvs:[[0,1],[1,1],[1,0],[0,0]]})^
let reopened=usd.read_stage(usd.encode(changed,'usdz')^,{format:'usdz'})^
let values=reopened.objects["/Tile"].v
let other=stage.change_fields(tile,null,"/Tile",{visible:false})^
let shadow=stage.compose(other)^;
[g.faces,g.geometry.uvs,stage.explain(reopened,"/Tile","uvs")^.field.dtype,
    values["inventory:id"]==9007199254740993u64,values["inspection:marks"],values.note,
    values.visibility,values["primvars:st:indices"],tile.objects["/Tile"].v.visibility,
    shadow.objects["/Tile"].v.visibility];
let obj=<mesh name:"Plane", positions:[[0,0,0],[1,0,0],[1,1,0],[0,1,0]],faces:[[0,1,2,3]],
    uvs:[[0,0],[1,0],[1,1],[0,1]]>
let doc=parse(format(obj,'usda')^,'usda')^
let fresh=stage.compose(doc)^;
[fresh.objects["/Plane"].v.faceVertexCounts,stage.explain(fresh,"/Plane","uvs")^.field.dtype,
    scene.validate(<scene <camera type:'perspective'> obj>)^,name(scene.load(dir++"tile.usda")^)];
let source=usd.read_stage(dir++"shot.usda")^
let zip=usd.encode(source,'usdz')^
let stage2=usd.read_stage(zip,{format:'usdz'})^
let full=stage.project(stage2,{physics:true})^
let simulation=phys.simulate(full.scene,{steps:4,sample_every:4})^
let frame=simulation.frames[0]
let door=[for (b in frame.bodies where b.id=="body-"++stage2.ids["/Hall/Door"]) b][0]
let flat=stage.compose(stage.flatten(stage2)^)^;
[stage2.objects["/Hall/Door"].v.visibility,flat.objects["/Hall/Hinge"].v["physics:body1"],
    frame.joints[0].anchor_a,frame.joints[0].anchor_b,door.mass,abs(door.angular_velocity[1]-math.pi/2)<0.00001,
    simulation.ticks];
let alt=usd.read_stage(dir++"variants.usda",{variants:{'/Desk':{style:"B"}}})^;
[alt.items[1].name,usd.read_stage(dir++"variants.usda")^.items[1].name,
    (parse("#usda 1.0\ndef Mesh \"Bad\" { point3f[] points = [(1,2)] }",'usda') is error),
    (parse("#usda 1.0\ndef Xform \"Bad\" { custom uint64 n = 18446744073709551616 }",'usda') is error),
    (stage.compose(<stage root:"loop.usda", <layer key:"loop.usda", <include src:"loop.usda">>>) is error)];
let advanced=usd.read_stage(dir++"advanced.usda")^
let unloaded=stage.compose(advanced.document,{payloads:false})^
let poses=stage.project(advanced)^.group;
[advanced.objects["/World/A"].v.size,advanced.objects["/World/A"].v.related,
    advanced.objects["/World/C"].v.related,unloaded.objects["/World/C"].v.size,
    abs(poses[1].position[2]+1)<0.00001,poses[2].position]
