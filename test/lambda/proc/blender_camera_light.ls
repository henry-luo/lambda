import bpy: lambda.scene.blender
import glb: lambda.scene.glb
import scene: lambda.scene

pn checks() array^ {
    let expected = input("test/scene3d/oracle/blender/reference-4.5.3.json",'json')^.camera_light_export
    var s = bpy.new_session()^
    let root = bpy.active_collection(s)
    let camera_data = bpy.camera_new(s,"Lens",0.5,0.25,50.0)^
    let light_data = bpy.light_new(s,"Bulb",25.0)^
    let eye = bpy.object_new(s,"Oracle camera",camera_data)^
    let lamp = bpy.object_new(s,"Oracle light",light_data)^
    let unset = bpy.set_scene_camera(s,eye)
    bpy.collection_link(s,root,eye)^
    bpy.collection_link(s,root,lamp)^
    bpy.object_set_transform(s,eye,[3,4,5])^
    bpy.set_scene_camera(s,eye)^
    let description_valid = scene.validate(bpy.to_scene(s)^)^
    let json = glb.parse_document(bpy.encode_glb(s)^)^.json
    let perspective = json.cameras[0].perspective
    let light = json.extensions.KHR_lights_punctual.lights[0]
    let camera_node = [for (node in json.nodes where node.camera == 0) node][0]
    let angle_matches = abs(perspective.yfov-expected.yfov) < 0.000001
    let energy_matches = abs(light.intensity-expected.point_intensity) < 0.00001
    let orient_matches = [camera_node.matrix[8],camera_node.matrix[9],camera_node.matrix[10]] == [0,1,0]
    let place_matches = [camera_node.matrix[12],camera_node.matrix[13],camera_node.matrix[14]] == [3,5,-4]
    return [unset is error, description_valid, angle_matches, energy_matches, orient_matches, place_matches,
        light.type == "point", perspective.znear == expected.znear and perspective.zfar == expected.zfar]
}

pn main() {
    return checks() ^ {^.message}
}
