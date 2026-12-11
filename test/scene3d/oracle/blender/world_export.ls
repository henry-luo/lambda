import bpy: lambda.scene.blender

pn main() {
    var s = bpy.new_session()^
    let root = bpy.active_collection(s)
    let parent = bpy.object_new(s,"Basis parent")^
    bpy.collection_link(s,root,parent)^
    bpy.object_set_transform(s,parent,[3,-2,1],[0.2,-0.4,0.3],[-2,1.5,0.75])^
    let mesh = bpy.mesh_new(s,"Asymmetric surface")^
    bpy.mesh_from_pydata(s,mesh,[[0,0,0],[2,0.3,0.5],[0.2,1.4,1.1]],[],[[0,1,2]])^
    bpy.mesh_set_uvs(s,mesh,[[0.1,0.2],[0.9,0.15],[0.35,0.8]])^
    let face = bpy.object_new(s,"Basis surface",mesh)^
    bpy.collection_link(s,root,face)^
    bpy.object_set_parent(s,face,parent)^
    bpy.object_set_transform(s,face,[0.6,0.5,0.4],[0.1,0.2,-0.35],[1,0.9,1.2])^
    let camera = bpy.camera_new(s,"Basis camera data",0.5,0.25,50)^
    let eye = bpy.object_new(s,"Basis camera",camera)^
    bpy.collection_link(s,root,eye)^
    bpy.object_set_parent(s,eye,parent)^
    bpy.object_set_transform(s,eye,[3,4,5],[0.15,-0.3,0.4])^
    output(bpy.encode_glb(s)^, "temp/blender-world-lambda.glb")^
}
