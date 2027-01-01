import usd: lambda.scene.usd
import crate: lambda.scene.usdc
import stage: lambda.scene.stage
let dir="test/scene3d/assets/usd/"
let layer=input(dir++"tile.usdc")^
let bytes=crate.encode(layer)^
let layout=crate.inspect(bytes)^
let tile=usd.read_stage(layer,{fields:{inventoryId:["inventory:id","uint64"]}})^
let coords=[[0,1],[1,1],[1,0],[0,0]]
let edited=stage.change_fields(tile,tile.document.root,"/Tile",
    {visible:false,uvs:coords,data:{inventoryId:18446744073709551615u64}})^
let raw=<usdLayer source:format(layer,'usda')^>
let encoded=usd.encode(edited,'usdc')^
let reopened=usd.read_stage(encoded)^
let v=reopened.objects["/Tile"].v
let room=usd.read_stage(dir++"shot.usda")^
let packaged=usd.read_stage(usd.encode(room,'usdz',{encoding:'usdc'})^)^
let mesh=<mesh name:"Panel",positions:[[0,0,0],[1,0,0],[0,1,0]],faces:[[0,1,2]],uvs:[[0,0],[1,0],[0,1]]>
let panel=usd.read_stage(format(mesh,'usdc')^)^;
[
    slice(bytes,0,8)==binary("PXR-USDC")^,layout.version==[0,11,0],len(layout.sections)==6,
    bytes==format(layer,'usdc')^,parse(bytes,'usdc')^.source==null,
    usd.read_stage(crate.encode(raw)^)^.objects["/Tile"].v.note=="灯",
    encoded!=bytes,v.visibility=="invisible",v["primvars:st"]==coords,
    v.note=="灯",v["inventory:id"]==18446744073709551615u64,
    stage.explain(reopened,"/Tile","uvs")^.field.dtype=="float2[]",
    stage.explain(reopened,"/Tile","uvs")^.metadata.interpolation.field.value=="faceVarying",
    packaged.document.root=="shot.usdc",packaged.document.layers["scene.usdc"].encoding=="usdc",
    packaged.objects["/Hall/Door"].v.visibility=="invisible",
    panel.objects["/Panel"].v["primvars:st"][1]==[1,0],
    crate.encode(<usdLayer <spec name:"Bad",kind:"def",<prop key:"x",dtype:"int",value:1.5>>>) is error,
    crate.encode(<usdLayer <spec name:"Bad",kind:"def",<prop key:"x.timeSamples",dtype:"float",value:1>>>) is error
]
