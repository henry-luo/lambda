import bpy: lambda.scene.blender
import glb: lambda.scene.glb
import scene: lambda.scene

pn checks() array^ {
    let target = input("test/scene3d/oracle/blender/reference-4.5.3.json",'json')^.texture_export
    let source = "test/scene3d/assets/pbr/checker.png"
    let pixels = input(source,'binary')^
    var s = bpy.new_session()^
    let tile = bpy.image_load(s,"Checker",source)^
    let normal = bpy.image_load(s,"Normal","test/scene3d/assets/pbr/normal.png")^
    let wrong_format = bpy.image_new(s,"Broken",binary("not a raster"))
    let material = bpy.material_new(s,"Checker material",[1,1,1,1])^
    let absent = bpy.material_set_image(s,material,'unsupported',tile)
    bpy.material_set_image(s,material,'base-color',tile)^
    bpy.material_set_image(s,material,'emissive',tile)^
    bpy.material_set_image(s,material,'normal',normal)^
    bpy.material_set_emission(s,material,[1,1,1],0.25)^
    let mesh = bpy.mesh_new(s,"Panel")^
    bpy.mesh_from_pydata(s,mesh,[[0,0,0],[1,0,0],[0,1,0]],[],[[0,1,2]])^
    bpy.mesh_set_uvs(s,mesh,[[0,0],[1,0],[0,1]])^
    bpy.mesh_set_material(s,mesh,material)^
    let obj = bpy.object_new(s,"Panel",mesh)^
    bpy.collection_link(s,bpy.active_collection(s),obj)^
    let camera = scene.camera({id:"camera",position:[0,2,2],target:[0,0,0]})
    let ready = scene.validate(bpy.to_scene(s,camera)^)^
    let json = glb.parse_document(bpy.encode_glb(s)^)^.json
    let mat = json.materials[0]
    let base = mat.pbrMetallicRoughness.baseColorTexture.index
    let image = json.images[json.textures[base].source]
    bpy.material_set_image(s,material,'normal',null)^
    let changed = glb.parse_document(bpy.encode_glb(s)^)^.json
    return [wrong_format is error, absent is error, ready, len(json.images)^ == 2, image.mimeType == target.mime_type,
        len(pixels) == json.bufferViews[image.bufferView].byteLength, mat.normalTexture.index != base,
        (json.textures[mat.emissiveTexture.index].source == json.textures[base].source) == target.shared_source and
            mat.emissiveFactor == target.emissive_factor,
        len(changed.textures)^ == 1 and changed.materials[0].normalTexture == null]
}

pn main() {
    return checks() ^ {^.message}
}
