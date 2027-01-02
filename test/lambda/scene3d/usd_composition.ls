import usd: lambda.scene.usd
import stage: lambda.scene.stage
let s=usd.read_stage("test/scene3d/assets/usd/composed.usda")^
let flat=stage.compose(stage.flatten(s)^)^;
[for (doc in [s,flat],let desk=doc.objects["/Desk"],let cfg=desk.metadata.customData.settings)
    [desk.v.parts,doc.objects["/Desk/Renamed"].v.size,doc.objects["/Desk/B"]==null,
        doc.objects["/Desk/Gloss"].schema,cfg.label,cfg.x,cfg.y]];
let changed=stage.compose(s.document,{variants:{'/Desk':{model:"simple"}}})^;
[changed.objects["/Desk/Default"].schema,changed.objects["/Desk/Gloss"]==null]
let office=usd.read_stage("test/scene3d/assets/usd/mounted.usda")^
let edited=stage.compose(stage.change_fields(office,null,"/Office/Worktop/Tray/C",{visible:false})^)^;
[edited.objects["/Office/Worktop"].v.parts,edited.objects["/Office/Worktop/Renamed"].v.size,
    edited.objects["/Office/Worktop/Tray/C"].v.visibility];
let root=parse("#usda 1.0\ndef Xform \"Root\" (references = @./parts/unit.usda@</Unit>) {}\n",'usda')^
let part=parse("#usda 1.0\ndef Xform \"Unit\" {\ncustom asset file = @./grid.png@\n}\n",'usda')^
let rebased=stage.flatten(stage.compose({root:"model.usda",layers:{'model.usda':root,'parts/unit.usda':part}})^)^;
stage.compose(rebased)^.objects["/Root"].v.file;
s.objects["/Desk"].v.priority
