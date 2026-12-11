import bpy: lambda.scene.blender

pn panel(var s, name, names, material) string^ {
    let mesh = bpy.mesh_new(s,name)^
    bpy.mesh_from_pydata(s,mesh,[[0,0,0],[2,0,0],[0,1,0]],[],[[0,1,2]])^
    for (layer in names) {
        let key = bpy.mesh_uv_layer_new(s,mesh,layer)^
        bpy.mesh_uv_layer_set(s,mesh,key,if (key == "Layout") [[0.11,0.12],[0.21,0.22],[0.31,0.32]]
            else [[0.51,0.52],[0.61,0.62],[0.71,0.72]])^
    }
    bpy.mesh_uv_layer_select(s,mesh,"Detail",true)^
    bpy.mesh_set_material(s,mesh,material)^
    let obj = bpy.object_new(s,name,mesh)^
    bpy.collection_link(s,bpy.active_collection(s),obj)^
    return obj
}

pn main() {
    var s = bpy.new_session()^
    let material = bpy.material_new(s,"UV material",[1,1,1,1])^
    let image = bpy.image_load(s,"Shared image","test/scene3d/assets/pbr/checker.png")^
    bpy.material_set_image(s,material,'base-color',image)^
    bpy.material_set_image(s,material,'emissive',image,"Layout")^
    bpy.material_set_emission(s,material,[1,1,1],0.25)^
    panel(s,"Primary",["Layout","Detail"],material)^
    panel(s,"Reversed",["Detail","Layout"],material)^
    output(bpy.encode_glb(s)^,"temp/blender-uv-lambda.glb")^
}
