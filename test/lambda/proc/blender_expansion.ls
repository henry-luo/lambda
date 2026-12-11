import bpy: lambda.scene.blender
import glb: lambda.scene.glb
import scene: lambda.scene

let REFERENCE = "test/scene3d/oracle/blender/expansion-4.5.3.json"

fn check_mesh(mesh, oracle) bool^ {
    let positions = mesh.vertices
    let correct_points = len(positions)^ == len(oracle.positions)^ and
        all([for (i,p in positions, axis in 0 to 2) abs(p[axis]-oracle.positions[i][axis]) < 0.000001]);
    correct_points and mesh.faces == oracle.faces and len(mesh.edges)^ == oracle.edges and
        (if (mesh.uvs1 == null) [mesh.uvs] else [mesh.uvs,mesh.uvs1]) == oracle.uvs
}

pn editing(expected) map^ {
    var s = bpy.new_session()^
    let mesh = bpy.mesh_new(s,"Panel")^
    bpy.mesh_from_pydata(s,mesh,[[0,0,0],[1,0,0],[1,1,0],[0,1,0],[0.0008,2,0],[0.0004,3,0]],[[4,5]],[[0,1,2,3]])^
    bpy.mesh_set_uvs(s,mesh,[[0,0.25],[0.25,0.25],[0.5,0.25],[0.75,0.25]])^
    bpy.mesh_uv_layer_new(s,mesh,"Detail")^
    bpy.mesh_uv_layer_set(s,mesh,"Detail",[[0.25,0],[0.25,0.25],[0.25,0.5],[0.25,0.75]])^
    bpy.mesh_set_face_smooth(s,mesh,[true])^
    bpy.mesh_set_corner_normals(s,mesh,[[0.25,0,1],[0.25,0,1],[0.25,0,1],[0.25,0,1]])^
    bpy.mesh_translate(s,mesh,[0.5,0,0],[1,2])^
    bpy.mesh_reverse_faces(s,mesh,[0])^
    let original = bpy.data_get(s,mesh,'mesh')^.geometry
    let wrong_face = bpy.mesh_reverse_faces(s,mesh,[1])
    let collapse = bpy.mesh_translate(s,mesh,[-1.5,0,0],[1,2])
    let atomic = bpy.data_get(s,mesh,'mesh')^.geometry == original
    let obj = bpy.object_new(s,"Panel",mesh)^
    let peer = bpy.object_new(s,"Other user",mesh)^
    let mat = bpy.material_new(s,"Panel")^
    bpy.mesh_set_material(s,mesh,mat)^
    let mirror = bpy.modifier_new(s,obj,'mirror',{use_mirror_u:true,use_mirror_v:true})^
    let first = bpy.depsgraph(s)^
    let first_mesh = bpy.evaluated_geometry(first,bpy.evaluated_get(first,obj)^)^
    bpy.modifier_set(s,obj,mirror,{use_axis:[true,true,false]})^
    let double = bpy.depsgraph(s,first)^
    let double_mesh = bpy.evaluated_geometry(double,bpy.evaluated_get(double,obj)^)^
    bpy.modifier_set(s,obj,mirror,{use_axis:[true,false,false],use_mirror_merge:false})^
    let unwelded = bpy.depsgraph(s,double)^
    let last_mesh = bpy.evaluated_geometry(unwelded,bpy.evaluated_get(unwelded,obj)^)^
    let triangulate = bpy.modifier_new(s,obj,'triangulate')^
    let bad_order = bpy.modifier_apply(s,obj,triangulate)
    let shared = bpy.modifier_apply(s,obj,mirror)
    let applied = bpy.modifier_apply(s,obj,mirror,true)^
    let baked = bpy.data_get(s,bpy.data_get(s,obj,'object')^.mesh,'mesh')^.geometry
    let after = bpy.depsgraph(s)^
    let tris = bpy.evaluated_geometry(after,bpy.evaluated_get(after,obj)^)^
    return {edit:check_mesh(original,expected.edited)^,atomic:wrong_face is error and collapse is error and atomic,
        mirror:check_mesh(first_mesh,expected.mirror)^,xy:check_mesh(double_mesh,expected.xy)^,
        unwelded:check_mesh(last_mesh,expected.unwelded)^,
        normals:first_mesh.normals[0] == [-0.25,0,-1] and first_mesh.normals[4] == [0.25,0,-1] and not first_mesh.flat,
        apply:bad_order is error and shared is error and applied and baked == last_mesh and
            bpy.data_get(s,peer,'object')^.mesh == mesh and len(tris.faces)^ == 4 and
            len(bpy.object_modifiers(s,obj)^) == 1 and bpy.evaluated_geometry(unwelded,bpy.evaluated_get(unwelded,obj)^)^ == last_mesh}
}

pn deletion(expected) map^ {
    var s = bpy.new_session()^
    let mesh = bpy.mesh_new(s,"Deletion")^
    let points = [[0,0,0],[1,0,0],[1,1,0],[0,1,0],[2,0,0],[2,1,0],[3,0,0],[4,0,0]]
    bpy.mesh_from_pydata(s,mesh,points,[[4,6]],[[0,1,2,3],[1,4,5,2]])^
    bpy.mesh_set_uvs(s,mesh,[for (i in 0 to 7) [i/8.0,0.25]])^
    let copy = bpy.mesh_copy(s,mesh)^
    bpy.mesh_delete_faces(s,mesh,[1])^
    bpy.mesh_delete_faces(s,copy,[1],'faces')^
    let only = bpy.data_get(s,mesh,'mesh')^.geometry
    let orphaned = bpy.data_get(s,copy,'mesh')^.geometry
    bpy.mesh_delete_faces(s,copy,[0],'faces')^
    let empty = bpy.data_get(s,copy,'mesh')^.geometry
    return {faces_only:check_mesh(only,expected.faces_only)^,faces:check_mesh(orphaned,expected.faces)^,
        loose:empty.vertices == [[2,0,0],[3,0,0],[4,0,0]] and empty.edges == [[0,1]] and len(empty.faces)^ == 0}
}

pn seam(expected) bool^ {
    var s = bpy.new_session()^
    let mesh = bpy.mesh_new(s,"Plane")^
    bpy.mesh_from_pydata(s,mesh,[[0,0,0],[0,1,0],[0,1,1],[0,0,1],[0.125,0,2],[0.0625,0,3]],[],[[0,1,2,3]])^
    let obj = bpy.object_new(s,"Plane",mesh)^
    let modifier = bpy.modifier_new(s,obj,'mirror')^
    var sizes = []
    for (distance in [0,0.125,0.126]) {
        bpy.modifier_set(s,obj,modifier,{merge_threshold:distance})^
        let graph = bpy.depsgraph(s)^
        let data = bpy.evaluated_geometry(graph,bpy.evaluated_get(graph,obj)^)^
        sizes = [*sizes,[len(data.vertices)^,len(data.faces)^]]
    }
    return sizes == expected
}

pn bevel(expected) map^ {
    var s = bpy.new_session()^
    let obj = bpy.primitive_cube_add(s)^
    let mesh = bpy.data_get(s,obj,'object')^.mesh
    let inset = bpy.material_new(s,"Inset")^
    let generated = bpy.material_new(s,"Generated")^
    bpy.mesh_set_materials(s,mesh,[inset,generated])^
    let edge = bpy.modifier_new(s,obj,'bevel',{width:0.2,limit_method:'angle',angle_limit:0.5,material:5})^
    let graph = bpy.depsgraph(s)^
    let result = bpy.evaluated_geometry(graph,bpy.evaluated_get(graph,obj)^)^
    let counts = [for (slot in 0 to 1) len([for (m in result.material_indices where m == slot) m])]
    let exported = glb.parse_document(bpy.encode_glb(s)^)^.json
    bpy.modifier_set(s,obj,edge,{angle_limit:math.pi/2})^
    let at_limit = bpy.depsgraph(s,graph)^
    let threshold_faces = bpy.evaluated_geometry(at_limit,bpy.evaluated_get(at_limit,obj)^)^.faces
    bpy.modifier_set(s,obj,edge,{angle_limit:2.0})^
    let skipped = bpy.depsgraph(s,graph)^
    let unchanged = bpy.evaluated_geometry(skipped,bpy.evaluated_get(skipped,obj)^)^
    bpy.modifier_set(s,obj,edge,{limit_method:'none',edge:[0,1],material:1})^
    let trimmed = bpy.depsgraph(s)^
    let selection = bpy.evaluated_geometry(trimmed,bpy.evaluated_get(trimmed,obj)^)^
    bpy.modifier_set(s,obj,edge,{edge:null,edges:[[0,1],[6,7]]})^
    let double_trim = bpy.depsgraph(s)^
    let both = bpy.evaluated_geometry(double_trim,bpy.evaluated_get(double_trim,obj)^)^
    bpy.modifier_set(s,obj,edge,{edges:null,segments:3})^
    let round_graph = bpy.depsgraph(s)^
    let rounded = bpy.evaluated_geometry(round_graph,bpy.evaluated_get(round_graph,obj)^)^
    return {selection:len(unchanged.faces)^ == expected.rejected_faces and len(result.vertices)^ == expected.positions,
        threshold:len(threshold_faces)^ == expected.threshold_faces,
        slots:counts == expected.face_material_counts and len(exported.meshes[0].primitives)^ == 2,
        trimmed:len([for (m in selection.material_indices where m == 1) m]) == 2 and
            len([for (m in both.material_indices where m == 1) m]) == 4,
        rounded:len([for (m in rounded.material_indices where m == 0) m]) == expected.face_material_counts[0] and
            len([for (m in rounded.material_indices where m == 1) m]) > expected.face_material_counts[1]}
}

fn camera(doc, label) => doc.cameras[[for (node in doc.nodes where node.name == label) node.camera][0]]

pn output_profile(expected) map^ {
    var s = bpy.new_session()^
    let root = bpy.active_collection(s)
    let optics = {type:'orthographic',ortho_scale:8,aspect:2}
    let auto = bpy.camera_new(s,"Auto",0.5,0.25,50,optics)^
    let vertical = bpy.camera_new(s,"Vertical",0.5,0.25,50,optics)^
    let lens = bpy.camera_new(s,"Lens",0.5,0.25,50,{lens:40,aspect:2})^
    bpy.camera_set(s,vertical,{sensor_fit:'vertical'})^
    let invalid = bpy.camera_set(s,lens,{aspect:0,clip_start:20})
    for (entry in [["Auto",auto],["Vertical",vertical],["Lens",lens]]) {
        let eye = bpy.object_new(s,entry[0],entry[1])^
        bpy.collection_link(s,root,eye)^
        if (entry[0] == "Auto") { bpy.set_scene_camera(s,eye)^ }
    }
    let mesh = bpy.mesh_new(s,"Surface")^
    bpy.mesh_from_pydata(s,mesh,[[0,0,0],[1,0,0],[0,1,0]],[],[[0,1,2]])^
    bpy.mesh_set_uvs(s,mesh,[[0,0],[1,0],[0,1]])^
    let m = bpy.material_new(s,"Physical surface",[1,1,1,0.5])^
    bpy.material_set_surface(s,m,{alpha_mode:'blend',use_backface_culling:false,normal_strength:0.6,occlusion_strength:0.4})^
    bpy.material_set_principled(s,m,{ior:1.4,transmission_weight:0.4,coat_weight:0.8,coat_roughness:0.2})^
    let texture = bpy.image_load(s,"Normal","test/scene3d/assets/pbr/normal.png")^
    bpy.material_set_image(s,m,'normal',texture)^
    bpy.material_set_image(s,m,'occlusion',texture)^
    bpy.mesh_set_material(s,mesh,m)^
    let panel = bpy.object_new(s,"Surface",mesh)^
    bpy.collection_link(s,root,panel)^
    let bad_surface = bpy.material_set_surface(s,m,{occlusion_strength:1.1,alpha_mode:'opaque'})
    let bad_pbr = bpy.material_set_principled(s,m,{ior:0.75})
    let graph = bpy.depsgraph(s)^
    let first = bpy.scene_snapshot(graph)^
    let doc = glb.parse_document(bpy.encode_glb(s)^)^.json
    let auto_glb = camera(doc,"Auto").orthographic
    let vertical_glb = camera(doc,"Vertical").orthographic
    let lens_glb = camera(doc,"Lens").perspective
    let mat = doc.materials[0]
    let oracle = expected.material
    let factors = mat.extensions
    let pbr = all([for (extension,fields in oracle.extensions)
        for (k,v in fields) abs(factors[extension][k]-v) < 0.000001])
    bpy.material_set_surface(s,m,{alpha_mode:'mask',alpha_cutoff:0.7,use_backface_culling:true})^
    bpy.camera_set(s,auto,{ortho_scale:4})^
    let next = bpy.scene_snapshot(bpy.depsgraph(s,graph)^,null,first)^
    let masked = glb.parse_document(bpy.encode_glb(s)^)^.json.materials[0]
    return {scene:scene.validate(first.scene)^ and scene.validate(next.scene)^,
        ortho:auto_glb == expected.cameras.Auto and
            [vertical_glb.xmag,vertical_glb.ymag] == expected.view_frame.Vertical,
        lens:invalid is error and abs(lens_glb.yfov-expected.cameras.Lens.yfov) < 0.000001 and
            lens_glb.aspectRatio == 2 and lens_glb.znear == 0.25 and lens_glb.zfar == 50,
        material:bad_surface is error and bad_pbr is error and pbr and mat.alphaMode == oracle.alpha_mode and
            mat.pbrMetallicRoughness.baseColorFactor[3] == oracle.alpha and mat.doubleSided == oracle.double_sided,
        coverage:abs(mat.normalTexture.scale-0.6) < 0.000001 and abs(mat.occlusionTexture.strength-0.4) < 0.000001 and
            masked.alphaMode == "MASK" and abs(masked.alphaCutoff-0.7) < 0.000001 and masked.doubleSided == null,
        reuse:next.reused_geometry == 1}
}

pn main() {
    let oracle = input(REFERENCE,'json')^
    return {mesh:editing(oracle.editing)^,deletion:deletion(oracle.deletion)^,seam:seam(oracle.seam)^,bevel:bevel(oracle.bevel)^,output:output_profile(oracle.export)^}
}
