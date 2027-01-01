import usd: lambda.scene.usd
import st: lambda.scene.stage
import phys: lambda.physics
import t: lambda.scene.transform
let canopy = <layer key:"canopy.usda", root:"Canopy",
    <group name:"Canopy",
        <mesh name:"Roof",
            <geometry type:'nurbs-patch',
                uVertexCount:3, vVertexCount:2, uOrder:3, vOrder:2,
                uKnots:[0,0,0,1,1,1], vKnots:[0,0,1,1],
                uRange:[0,1], vRange:[0,1],
                points:[[0,2,2], [0,2,0], [2,4,2],
                        [2,4,0], [4,2,2], [4,2,0]]>>>>

let street = <layer key:"street.usda", root:"Street",
    <group name:"Street",
        <group name:"East", src:"./canopy.usda">
        <group name:"West", src:"./canopy.usda", position:[5,0,0]>>>

let shot = <layer key:"shot.usda", root:"Street",
    <include src:"./street.usda">
    <override target:"/Street/East/Roof", visible:false>>;

let project=<stage root:"shot.usda", *[shot, street, canopy]>
let city=usd.read_stage(usd.encode(project,'usdz')^)^
let east="/Street/East/Roof"
let west="/Street/West/Roof"
let reveal=st.change_fields(city,null,east,{visible:true})^
let swap=st.compose(st.change_fields(reveal,null,west,{visible:false})^)^;
[city.objects[east].v.visibility,city.objects[west].schema,len(st.project(city)^.geometry),
    st.explain(city,east,"visible")^.key,st.explain(city,west,"points")^.key,
    swap.objects[east].v.visibility,swap.objects[west].v.visibility,city.objects[west].v.visibility];
let twins=<layer root:"Street",
    <override target:"/Street/East/Roof",visible:true>
    <override target:"/Street/West/Roof",visible:false>>
let edits=[for (n in content(usd.from_scene(twins)^)^ where name(n)^=='spec') n];
[len(edits),len(content(edits[0])^)];
let profile={fields:{inventoryId:["inventory:id","uint64"],inspectionMarks:["inspection:marks","point3f[]"]}}
let rack=<group name:"Rack",data:{inventoryId:9007199254740993u64,inspectionMarks:[]}>
let original=st.compose(usd.from_scene(rack,profile)^,profile)^
let editDoc=st.change_fields(original,original.document.root,"/Rack",{data:{inventoryId:42u64}})^
let revised=st.compose(editDoc,profile)^;
[st.project(original)^.group[0].data.inventoryId==9007199254740993u64,
    st.project(revised)^.group[0].data.inventoryId,st.explain(revised,"/Rack","data.inspectionMarks")^.field.dtype,
    usd.from_scene(rack) is error];
let tile=usd.read_stage("test/scene3d/assets/usd/tile.usda")^
let update=st.change_fields(tile,null,"/Tile",{uvs:[[0,1],[1,1],[1,0],[0,0]]})^
let layer=st.flatten(st.compose(update)^)^;
st.project(st.compose(layer)^)^.geometry[0].geometry.uvs;
let cam=<camera name:"Eye",type:'perspective',position:[5,2,6],target:[1,0,0],fov:50,aspect:1.5>
let eye=st.project(st.compose(usd.from_scene(cam)^)^)^.group[0];
[abs(eye.fov-50)<0.00001,abs(eye.aspect-1.5)<0.00001,abs(eye.target[0]-5+4/sqrt(56))<0.00001];
let transforms=[for (i in 0 to 2) t.matrix([i,0,0],[0,i*0.2,0],[1,1,1])^]
let mesh=<mesh name:"Tiles",positions:[[0,0,0],[1,0,0],[1,1,0],[0,1,0]],faces:[[0,1,2,3]],
    instances:transforms,uvs:[[0,0],[1,0],[1,1],[0,1]],<material type:'standard',<texture src:"./grid.png">>>
let tex=input("test/scene3d/assets/pbr/checker.png",'binary')^
let zip=usd.encode(mesh,'usdz',{resources:{'grid.png':tex}})^
let batch=usd.read_stage(zip)^
let projected=st.project(batch)^
let pick=projected.mappings[projected.group[0].id];
[batch.items[0].schema,len(batch.document.assets),len(projected.group[0].instances),projected.group[0].instances[2][12],projected.group[0][1][0].src!=null,
    pick.prototype,pick.ids,usd.encode(mesh,'usdz') is error];
let world=<scene <physics gravity:[0,-9.81,0]>
    <'rigid-body' id:"arm",type:'dynamic',
        <collider id:"tip",shape:'sphere',radius:0.1,position:[0,1,0],density:21,friction:0.3,restitution:0.8>
        <collider id:"arm1",shape:'box',size:[0.2,1.8,0.2]>>>
let data=usd.from_scene(world)^
let s=st.compose(data)^
let v=st.project(s,{physics:true})^
let c=v.group[2].physics.colliders;
[phys.validate(v.scene)^,len(c),c[0].position,abs(c[0].restitution-0.8)<0.00001,c[0].density,abs(c[0].friction-0.3)<0.00001]
