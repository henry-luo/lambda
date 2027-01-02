import usd: lambda.scene.usd
import crate: lambda.scene.usdc
import scene: lambda.scene
import stage: lambda.scene.stage
let dir="test/scene3d/assets/usd/"
let path=dir++"tile.usdc"
let bytes=input(path,'binary')^
let layout=crate.inspect(bytes)^
let layer=input(path)^
let tile=usd.read_stage(path,{fields:{inventoryId:["inventory:id","uint64"]}})^
let v=tile.objects["/Tile"].v
let zip=usd.read_stage(dir++"crate.usdz")^
let mixed=usd.read_stage(dir++"hybrid.usdz")^
let coords=[[0,1],[1,1],[1,0],[0,0]]
let edited=stage.change_fields(tile,tile.document.root,"/Tile",{visible:false,uvs:coords})^
let changed=stage.compose(edited)^
let revised=stage.change_fields(tile,tile.document.root,"/Tile",{data:{inventoryId:18446744073709551615u64}})^
let flat=stage.flatten(changed)^
let shadow=stage.change_fields(changed,null,"/Tile",{visible:true})^
let mounted=stage.compose(stage.change_fields(mixed,"scene.usdc","/Hall/Door",{size:2})^)^
let exported=usd.read_stage(usd.encode(edited,'usdz')^)^
let remapped=usd.read_stage(usd.encode(mixed,'usdz')^)^;
[
    len(layout.sections)==6,
    name(layer)=='usdLayer',
    layer.source==null, layer.encoding=="usdc", layer.byteLength==len(bytes),
    input(path,'usdc')^.encoding=="usdc",
    parse(bytes,'usd')^.encoding=="usdc",
    parse(bytes)^.encoding=="usdc",
    zip.document.layers[zip.document.root].source==null,
    mixed.document.layers["scene.usdc"].source==null,
    mounted.objects["/Hall/Door"].v.size==200,
    edited.layers[tile.document.root].source==null,
    stage.compose(revised)^.objects["/Tile"].v["inventory:id"]==18446744073709551615u64,
    changed.objects["/Tile"].v["primvars:st"]==coords,
    v["primvars:st"][0]==[0,0], v.visibility==null,
    stage.explain(changed,"/Tile","uvs")^.metadata.interpolation.field.value=="faceVarying",
    shadow.layers[shadow.session].source==null,
    stage.compose(shadow)^.objects["/Tile"].v.visibility=="inherited",
    flat.source==null,
    stage.compose(flat)^.objects["/Tile"].v["inventory:id"]==9007199254740993u64,
    stage.change_fields(tile,tile.document.root,"/Tile",{uvs:[[1,2,3]]}) is error,
    format(flat,'usda')^!=null,
    v.note=="灯", v["inventory:id"]==9007199254740993u64,
    v["inspection:marks"]==[],
    stage.explain(tile,"/Tile","uvs")^.field.dtype=="float2[]",
    stage.project(zip)^.geometry[0].geometry.uvs==[0,1,1,1,1,0,0,0],
    mixed.objects["/Hall/Door"].v.visibility=="invisible",
    stage.project(mixed,{physics:true})^.scene!=null,
    name(scene.load(path)^)=='group',
    name(scene.load(bytes)^)=='group',
    usd.read_stage(parse(usd.encode(edited)^,'usda')^)^.objects["/Tile"].v.visibility=="invisible",
    exported.document.root=="tile.usda",
    exported.objects["/Tile"].v.visibility=="invisible",
    remapped.document.layers["scene.usda"]!=null,
    remapped.objects["/Hall/Door"].v.size==50,
    parse(slice(bytes,0,len(bytes)-1),'usdc') is error,
    parse(binary("PXR-USDC")^,'usdc') is error,
    parse(binary("#usda 1.0")^,'usdc') is error
]
