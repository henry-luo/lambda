// Blender-style authoring uses explicit session edits (S9.1.2, S9.1.3v4).
import scene: lambda.scene
import glb: lambda.scene.glb
import transforms: lambda.scene.transform
import vectors: lambda.scene.camera
import geometry: lambda.scene.blender.mesh
import color: lambda.color
import media: lambda.doc.media
import exporter: lambda.scene.blender.export
import evaluation: lambda.scene.blender.evaluation
import mesh_edit: lambda.scene.blender.mesh_edit
import uv: lambda.scene.blender.uv

let ZERO = [0.0,0.0,0.0]
let UNIT = [1.0,1.0,1.0]
let BASIS = [1,0,0,0, 0,0,-1,0, 0,1,0,0, 0,0,0,1]
let INVERSE_BASIS = [1,0,0,0, 0,0,1,0, 0,-1,0,0, 0,0,0,1]
let DEFAULT_MATERIAL = {name:"Default Material",rgba:[0.8,0.8,0.8,1.0], metallic:0.0, roughness:0.5, images:{}}
let CAMERA_DEFAULTS = {type:'perspective',lens:null,aspect:null,sensor_fit:'auto',sensor_width:36.0,sensor_height:24.0,ortho_scale:6.0}
let MATERIAL_SURFACE = {alpha_mode:'auto',alpha_cutoff:0.5,use_backface_culling:null,normal_strength:1.0,occlusion_strength:1.0}
let MAP_ATTRIBUTES = {'base-color':"texture",normal:"normal-texture",
    'metallic-roughness':"metal-rough-texture",occlusion:"occlusion-texture",emissive:"emissive-texture"}

pub pn new_session() map^ {
    let root = uuid()^
    return {blocks: {[root]:{id:root, kind:'collection', name:"Collection", key:"collection-0",
        objects:[]}}, next_key:1, scene_camera:null, root_collection:root, active_collection:root, active_object:null, selected:[]}
}

pub fn active_collection(s) => s.active_collection
pub fn active_object(s) => s.active_object
pub fn selected_objects(s) array => s.selected
pub fn data_blocks(s, kind) array => [for (id,block in s.blocks where block != null and block.kind == kind) block]

pub fn data_find(s, kind, preferred_name) =>
    [for (block in data_blocks(s,kind) where block.name == preferred_name) block.id][0]

pub fn data_get(s, id, kind) map^ {
    let block = if (id is string) s.blocks[id] else null;
    if (block == null or block.kind != kind) raise error("blender: invalid or removed data-block handle")
    else block
}

fn free_name(s, kind, stem, preferred_name, sequence, excluded_id) string^ {
    let found = data_find(s,kind,preferred_name);
    if (found == null or found == excluded_id) preferred_name
    else {
        let digits = string(sequence)
        let suffix = if (sequence < 10) "00" ++ digits else if (sequence < 100) "0" ++ digits else digits;
        free_name(s,kind,stem,stem ++ "." ++ suffix,sequence+1,excluded_id)^
    }
}

fn name_stem(preferred_name) string^ {
    let parts = split(preferred_name,".")
    let tail = parts[len(parts)-1]
    let suffix = if (len(parts) > 1 and len(tail) >= 3 and len(tail) <= 8) int(tail) else null;
    if (suffix is int and suffix >= 0)
        join([for (i,p in parts where i < len(parts)-1) p],".")^ else preferred_name
}

fn block_name(s, kind, preferred_name, excluded_id = null) string^ {
    let checked = if (not (preferred_name is string) or preferred_name == "") raise error("blender: a data-block requires a name");
    free_name(s,kind,name_stem(preferred_name)^,preferred_name,1,excluded_id)^
}

pn add_block(var s, kind, preferred_name, fields) string^ {
    let assigned = block_name(s,kind,preferred_name)^
    let id = uuid()^
    let key = string(kind) ++ "-" ++ string(s.next_key)^
    s = {*:s, next_key:s.next_key+1, blocks:{*:s.blocks, [id]:{*:fields, id:id, kind:kind, name:assigned, key:key}}}
    return id
}

pn put_block(var s, block) {
    s = {*:s, blocks:{*:s.blocks, [block.id]:block}}
}

pub pn mesh_new(var s, preferred_name) string^ {
    return add_block(s,'mesh',preferred_name,{geometry:geometry.empty(), materials:[]})^
}

pub pn data_copy(var s, kind, id) string^ {
    let block = data_get(s,id,kind)^
    let fields = if (kind == 'object')
        {*:block,modifiers:[for (entry in block.modifiers) {*:entry,id:uuid()^}]}
        else block
    return add_block(s,kind,block.name,fields)^
}

pub pn mesh_copy(var s, id) string^ {
    return data_copy(s,'mesh',id)^
}

pub pn mesh_from_pydata(var s, id, vertices, edges, faces, shade_flat = true) bool^ {
    let mesh = data_get(s,id,'mesh')^
    let result = geometry.from_pydata(vertices,edges,faces,shade_flat)^
    put_block(s,{*:mesh,geometry:result})
    return true
}

pub pn mesh_translate(var s, id, displacement, indices = null) bool^ {
    let mesh = data_get(s,id,'mesh')^
    let result = mesh_edit.translate(mesh.geometry,displacement,indices)^
    put_block(s,{*:mesh,geometry:result})
    return true
}

pub pn mesh_reverse_faces(var s, id, indices = null) bool^ {
    let mesh = data_get(s,id,'mesh')^
    let result = mesh_edit.reverse_faces(mesh.geometry,indices)^
    put_block(s,{*:mesh,geometry:result})
    return true
}

pub pn mesh_delete_faces(var s, id, indices, mode = 'faces_only') bool^ {
    let mesh = data_get(s,id,'mesh')^
    let result = mesh_edit.delete_faces(mesh.geometry,indices,mode)^
    put_block(s,{*:mesh,geometry:result})
    return true
}

pub pn mesh_weld(var s, id, distance = 0.0001, indices = null) map^ {
    let mesh = data_get(s,id,'mesh')^
    let result = mesh_edit.weld(mesh.geometry,indices,distance)^
    if (result.merged > 0) { put_block(s,{*:mesh,geometry:result.geometry}) }
    return {merged:result.merged,removed_faces:result.removed_faces}
}

pub pn mesh_extrude_faces(var s, id, faces, displacement) array^ {
    let mesh = data_get(s,id,'mesh')^
    let result = mesh_edit.extrude(mesh.geometry,faces,displacement)^
    put_block(s,{*:mesh,geometry:result.geometry})
    return result.faces
}

pub pn mesh_solidify(var s, id, thickness, offset = -1.0) bool^ {
    let mesh = data_get(s,id,'mesh')^
    let result = mesh_edit.solidify(mesh.geometry,thickness,offset)^
    put_block(s,{*:mesh,geometry:result})
    return true
}

fn checked_uvs(mesh, uvs) bool^ {
    if (uvs != null and (not (uvs is array) or len(uvs) != len(mesh.corners)^ or
            not all([for (pair in uvs) transforms.vector(pair,2)])))
        raise error("blender: expected one UV pair per face corner")
    return true
}

pub fn mesh_uv_layers(s, id) map^ => uv.describe(data_get(s,id,'mesh')^.geometry)^

fn uv_name(mesh, preferred_name) string^ {
    let checked = if (not (preferred_name is string) or preferred_name == "") raise error("blender: expected a UV layer name");
    if (uv.index(mesh,preferred_name) == null) preferred_name
    else {
        let stem = name_stem(preferred_name)^;
        [for (suffix in [".001",".002",".003"], let candidate = stem ++ suffix
            where uv.index(mesh,candidate) == null) candidate][0]
    }
}

fn uv_index(mesh, name) int^ {
    let index = uv.index(mesh,name);
    if (index == null) raise error("blender: unknown UV layer") else index
}

pub pn mesh_uv_layer_new(var s, id, preferred_name = "UVMap", do_init = true) string^ {
    let mesh = data_get(s,id,'mesh')^
    let layers = uv.layers(mesh.geometry)
    if (not (do_init is bool)) raise error("blender: expected a Boolean do_init flag")
    if (len(layers)^ >= uv.LIMIT) raise error("blender: mesh supports at most two UV layers")
    let name = uv_name(mesh.geometry,preferred_name)^
    let active = uv.active(mesh.geometry)
    let values = if (not do_init) [for (corner in mesh.geometry.corners) [0.0,0.0]]
        else if (len(layers)^ > 0) layers[active].coords else uv.initialize(mesh.geometry)^
    put_block(s,{*:mesh,geometry:uv.store(mesh.geometry,[*layers,{name:name,coords:values}],active,uv.render(mesh.geometry))})
    return name
}

pub pn mesh_uv_layer_set(var s, id, name, coords) bool^ {
    let mesh = data_get(s,id,'mesh')^
    let index = uv_index(mesh.geometry,name)^
    if (coords == null) raise error("blender: expected UV layer coordinates")
    let checked = checked_uvs(mesh.geometry,coords)^
    let layers = [for (i,layer in uv.layers(mesh.geometry)^) if (i == index) {*:layer,coords:coords} else layer]
    put_block(s,{*:mesh,geometry:uv.store(mesh.geometry,layers,uv.active(mesh.geometry),uv.render(mesh.geometry))})
    return true
}

pub pn mesh_uv_layer_select(var s, id, name, for_render = false) bool^ {
    let mesh = data_get(s,id,'mesh')^
    let index = uv_index(mesh.geometry,name)^
    if (not (for_render is bool)) raise error("blender: expected a Boolean for_render flag")
    let active = if (for_render) uv.active(mesh.geometry) else index
    let render = if (for_render) index else uv.render(mesh.geometry)
    put_block(s,{*:mesh,geometry:uv.store(mesh.geometry,uv.layers(mesh.geometry),active,render)})
    return true
}

pub pn mesh_uv_layer_rename(var s, id, name, preferred_name) string^ {
    let mesh = data_get(s,id,'mesh')^
    let index = uv_index(mesh.geometry,name)^
    if (name == preferred_name) { return name }
    let assigned = uv_name(mesh.geometry,preferred_name)^
    let layers = [for (i,layer in uv.layers(mesh.geometry)^) if (i == index) {*:layer,name:assigned} else layer]
    put_block(s,{*:mesh,geometry:uv.store(mesh.geometry,layers,uv.active(mesh.geometry),uv.render(mesh.geometry))})
    return assigned
}

pub pn mesh_uv_layer_remove(var s, id, name) bool^ {
    let mesh = data_get(s,id,'mesh')^
    let index = uv_index(mesh.geometry,name)^
    let layers = [for (i,layer in uv.layers(mesh.geometry)^ where i != index) layer]
    put_block(s,{*:mesh,geometry:uv.store(mesh.geometry,layers,0,0)})
    return true
}

pub pn mesh_set_uvs(var s, id, uvs) bool^ {
    let mesh = data_get(s,id,'mesh')^
    let first = uv.layers(mesh.geometry)[0]
    if (first == null and uvs == null) { return true }
    if (uvs == null) { return mesh_uv_layer_remove(s,id,first.name)^ }
    if (first == null) {
        let checked = checked_uvs(mesh.geometry,uvs)^
        let layer = {name:uv.DEFAULT_NAME,coords:uvs}
        put_block(s,{*:mesh,geometry:uv.store(mesh.geometry,[layer],0,0)})
        return true
    }
    return mesh_uv_layer_set(s,id,first.name,uvs)^
}

pub fn mesh_users(s, id) array^ {
    let mesh = data_get(s,id,'mesh')^;
    [for (obj in data_blocks(s,'object') where obj.mesh == mesh.id) obj.id]
}

fn material_values(rgba, metallic, roughness) map^ {
    let checked = if (not transforms.vector(rgba,4)^ or not all([for (x in [*rgba,metallic,roughness])
            transforms.numeric(x) and x >= 0 and x <= 1]))
        raise error("blender: expected linear RGBA, metallic and roughness within [0,1]");
    {rgba:rgba, metallic:metallic, roughness:roughness}
}

pub pn material_new(var s, preferred_name, rgba = [0.8,0.8,0.8,1.0], metallic = 0.0, roughness = 0.5) string^ {
    return add_block(s,'material',preferred_name,{*:material_values(rgba,metallic,roughness)^,images:{}})^
}

pub pn material_set(var s, id, rgba = null, metallic = null, roughness = null) bool^ {
    let material = data_get(s,id,'material')^
    let values = material_values(if (rgba == null) material.rgba else rgba,
        if (metallic == null) material.metallic else metallic,
        if (roughness == null) material.roughness else roughness)^
    put_block(s,{*:material,*:values})
    return true
}

// The alpha mode controls coverage. The RGBA factor and maps are independent.
pub pn material_set_surface(var s, id, settings) bool^ {
    let material = data_get(s,id,'material')^
    if (not (settings is map) or not all([for (k,v in settings) contains(["alpha_mode","alpha_cutoff","use_backface_culling","normal_strength","occlusion_strength"],string(k)^)^]))
        raise error("blender: unknown material surface setting")
    let prior = if (material.surface == null) MATERIAL_SURFACE else material.surface
    let surface = {*:prior,*:settings}
    if (not contains(['auto','opaque','blend','mask'],surface.alpha_mode)^ or
        (surface.use_backface_culling != null and not (surface.use_backface_culling is bool)) or
        not transforms.numeric(surface.alpha_cutoff)^ or surface.alpha_cutoff <= 0 or surface.alpha_cutoff > 1 or
        not transforms.numeric(surface.normal_strength)^ or surface.normal_strength < 0 or
        not transforms.numeric(surface.occlusion_strength)^ or surface.occlusion_strength < 0 or surface.occlusion_strength > 1)
        raise error("blender: invalid material alpha, culling or texture strength settings")
    put_block(s,{*:material,surface:surface})
    return true
}

pub pn material_set_principled(var s, id, settings) bool^ {
    let material = data_get(s,id,'material')^
    let unit_factors = ["transmission_weight","coat_weight","coat_roughness"]
    if (not (settings is map) or
        not all([for (k,v in settings) contains(["ior",*unit_factors],string(k)^)^]))
        raise error("blender: unknown Principled material setting")
    let values = if (material.principled == null) settings else {*:material.principled,*:settings}
    if ((values.ior != null and (not transforms.numeric(values.ior)^ or values.ior < 1)) or
        not all([for (k in unit_factors, let v = values[k]) v == null or (transforms.numeric(v)^ and v >= 0 and v <= 1)]))
        raise error("blender: Principled IOR must be at least one and weights and roughness within [0,1]")
    put_block(s,{*:material,principled:values})
    return true
}

pub pn image_new(var s, preferred_name, bytes) string^ {
    if (not (bytes is binary) or len(bytes) < 8 or len(bytes) > 64*1024*1024)
        raise error("blender: expected a packed PNG or JPEG image of at most 64 MiB")
    let mime = media.sniff_image(bytes)^
    if (mime == null or not contains(["image/png","image/jpeg"],mime.type)^)
        raise error("blender: packed image must be PNG or JPEG")
    let src = media.data_uri(bytes,mime.type)^
    return add_block(s,'image',preferred_name,{src:src,mime:mime.type})^
}

pub pn image_load(var s, preferred_name, path) string^ {
    let bytes = input(path,'binary')^
    return image_new(s,preferred_name,bytes)^
}

pub pn material_set_image(var s, id, channel, image_id, uv_layer = null) bool^ {
    let material = data_get(s,id,'material')^
    let key = string(channel)^
    if (MAP_ATTRIBUTES[key] == null) raise error("blender: unknown Principled texture channel")
    if (uv_layer != null and (not (uv_layer is string) or uv_layer == ""))
        raise error("blender: expected a UV layer name")
    let image = if (image_id == null) null else data_get(s,image_id,'image')^
    let binding = if (image == null) null else uv_layer
    let uv_maps = if (material.uv_maps == null) {[key]:binding} else {*:material.uv_maps,[key]:binding}
    put_block(s,{*:material,images:{*:material.images,[key]:if (image == null) null else image.id},uv_maps:uv_maps})
    return true
}

pub pn material_set_emission(var s, id, rgb, strength = 1.0) bool^ {
    let material = data_get(s,id,'material')^
    if (not transforms.vector(rgb,3)^ or not all([for (c in rgb) c >= 0 and c <= 1]) or
        not transforms.numeric(strength)^ or strength < 0)
        raise error("blender: emission needs linear RGB within [0,1] and nonnegative strength")
    put_block(s,{*:material,emissive:rgb,emissive_strength:strength})
    return true
}

pub pn mesh_set_face_smooth(var s, id, flags) bool^ {
    let mesh = data_get(s,id,'mesh')^
    if (not (flags is array) or len(flags) != len(mesh.geometry.faces)^ or
            not all([for (flag in flags) flag is bool]))
        raise error("blender: expected one smoothing flag per face")
    put_block(s,{*:mesh,geometry:geometry.with_face_smooth(mesh.geometry,flags)^})
    return true
}

pub fn mesh_corner_normals(s, id) array^ =>
    geometry.effective_normals(data_get(s,id,'mesh')^.geometry)^

pub pn mesh_set_corner_normals(var s, id, normals) bool^ {
    let mesh = data_get(s,id,'mesh')^
    if (normals != null and (not (normals is array) or len(normals) != len(mesh.geometry.corners)^ or
            not all([for (n in normals) transforms.vector(n,3)])))
        raise error("blender: expected one normal triplet per face corner")
    put_block(s,{*:mesh,geometry:{*:mesh.geometry,normals:normals}})
    return true
}

pub pn mesh_set_materials(var s, id, slots, face_indices = null) bool^ {
    let mesh = data_get(s,id,'mesh')^
    if (not (slots is array) or len(slots) > 256)
        raise error("blender: expected an array of at most 256 material slots")
    let materials = [for (slot in slots) if (slot == null) null else data_get(s,slot,'material')^.id]
    if (face_indices != null and (not (face_indices is array) or len(face_indices) != len(mesh.geometry.faces)^ or
            not all([for (i in face_indices) i is int and i >= 0 and i < max(1,len(materials))])))
        raise error("blender: expected a material slot index for each polygon")
    put_block(s,{*:mesh,materials:materials,geometry:{*:mesh.geometry,material_indices:face_indices}})
    return true
}

pub pn mesh_set_material(var s, mesh_id, material_id) bool^ {
    return mesh_set_materials(s,mesh_id,if (material_id == null) [] else [material_id])^
}

fn camera_options(previous, settings) map^ {
    let keys = ["type","angle_y","clip_start","clip_end","lens","aspect","ortho_scale","sensor_fit","sensor_width","sensor_height"]
    let checked = if (not (settings is map) or not all([for (k,v in settings) contains(keys,string(k)^)^]))
        raise error("blender: unknown camera setting")
    let data = {*:CAMERA_DEFAULTS,*:previous,*:settings}
    let positive = [data.clip_start,data.clip_end,data.sensor_width,data.sensor_height,data.ortho_scale,
        *(if (data.lens == null) [] else [data.lens]),*(if (data.aspect == null) [] else [data.aspect])];
    if (not contains(['perspective','orthographic'],data.type)^ or not contains(['auto','horizontal','vertical'],data.sensor_fit)^ or
        not all([for (value in positive) transforms.numeric(value)^ and value > 0]) or
        data.clip_end <= data.clip_start or not transforms.numeric(data.angle_y)^ or data.angle_y <= 0 or data.angle_y >= math.pi)
        raise error("blender: invalid camera type, lens, framing or clipping planes")
    else data
}

pub pn camera_new(var s, preferred_name, angle_y = 0.47108996, clip_start = 0.1, clip_end = 1000.0, settings = {}) string^ {
    let data = camera_options({angle_y:angle_y,clip_start:clip_start,clip_end:clip_end},settings)^
    return add_block(s,'camera',preferred_name,data)^
}

pub pn camera_set(var s, id, settings) bool^ {
    let camera = data_get(s,id,'camera')^
    let data = camera_options(camera,settings)^
    put_block(s,data)
    return true
}

pub pn light_new(var s, preferred_name, energy = 10.0, rgb = [1,1,1]) string^ {
    if (not transforms.numeric(energy)^ or energy < 0 or not transforms.vector(rgb,3)^ or
        not all([for (c in rgb) c >= 0 and c <= 1]))
        raise error("blender: expected point-light watts and linear RGB within [0,1]")
    return add_block(s,'light',preferred_name,{energy:energy,rgb:rgb})^
}

fn object_data(s, data_id) any^ {
    let data = if (data_id is string) s.blocks[data_id] else null;
    if (data_id != null and (data == null or not contains(['mesh','camera','light'],data.kind)^))
        raise error("blender: object data must be a mesh, camera or light in this session")
    else data
}

pub pn object_new(var s, preferred_name, data_id = null) string^ {
    let data = object_data(s,data_id)^
    return add_block(s,'object',preferred_name,{data:data_id, mesh:if (data.kind == 'mesh') data.id else null,
        parent:null, modifiers:[], hide_render:false, hide_viewport:false, location:ZERO, rotation:ZERO, scale:UNIT})^
}

fn uses_boolean_operand(owner, id) bool^ =>
    any([for (modifier in owner.modifiers)
        modifier.kind == 'boolean' and modifier.settings.operand == id])

pub pn object_set_data(var s, id, data_id) bool^ {
    let obj = data_get(s,id,'object')^
    let current = object_data(s,obj.data)^
    let data = object_data(s,data_id)^
    if ((current != null and data != null and current.kind != data.kind) or
            (data == null and (len(obj.modifiers)^ > 0 or
                any([for (owner in data_blocks(s,'object')) uses_boolean_operand(owner,id)^]))))
        raise error("blender: object data reassignment must preserve its type and modifier inputs")
    put_block(s,{*:obj,data:data_id,mesh:if (data.kind == 'mesh') data.id else null})
    if (id == s.scene_camera and data == null) { s = {*:s,scene_camera:null} }
    return true
}

pub pn set_scene_camera(var s, object_id) bool^ {
    let camera = if (object_id == null) null else data_get(s,object_id,'object')^
    if (camera != null and (s.blocks[camera.data].kind != 'camera' or not is_linked(s,camera.id)^))
        raise error("blender: the active scene camera must be linked and have camera data")
    s = {*:s,scene_camera:object_id}
    return true
}

pub pn data_rename(var s, kind, id, preferred_name) string^ {
    let block = data_get(s,id,kind)^
    let assigned = block_name(s,kind,preferred_name,id)^
    put_block(s,{*:block,name:assigned})
    return assigned
}

pub pn collection_new(var s, preferred_name) string^ {
    return add_block(s,'collection',preferred_name,{objects:[]})^
}

pub pn material_remove(var s, id) bool^ {
    let material = data_get(s,id,'material')^
    if (any([for (mesh in data_blocks(s,'mesh')) contains(mesh.materials,material.id)^]))
        raise error("blender: material still has users")
    s = {*:s,blocks:{*:s.blocks,[id]:null}}
    return true
}

pub pn set_active_collection(var s, id) bool^ {
    let item = data_get(s,id,'collection')^
    s = {*:s,active_collection:item.id}
    return true
}

fn is_linked(s, id) bool^ => any([for (c in data_blocks(s,'collection')) contains(c.objects,id)^])

pub pn collection_link(var s, collection_id, object_id) bool^ {
    let c = data_get(s,collection_id,'collection')^
    let obj = data_get(s,object_id,'object')^
    if (contains(c.objects,obj.id)^) raise error("blender: object is already linked to collection")
    put_block(s,{*:c, objects:[*c.objects,obj.id]})
    return true
}

fn clear_context(s, id) map => {*:s, selected:[for (item in s.selected where item != id) item],
    active_object:if (s.active_object == id) null else s.active_object,
    scene_camera:if (s.scene_camera == id) null else s.scene_camera}

pub pn collection_unlink(var s, collection_id, object_id) bool^ {
    let c = data_get(s,collection_id,'collection')^
    let obj = data_get(s,object_id,'object')^
    if (not contains(c.objects,obj.id)^) raise error("blender: object is not in collection")
    var updated = s
    put_block(updated,{*:c, objects:[for (item in c.objects where item != obj.id) item]})
    s = if (is_linked(updated,obj.id)^) updated else clear_context(updated,obj.id)
    return true
}

pub pn collection_remove(var s, id) bool^ {
    let item = data_get(s,id,'collection')^
    if (id == s.root_collection) raise error("blender: cannot remove the initial collection")
    var updated = {*:s, blocks:{*:s.blocks,[id]:null},
        active_collection:if (s.active_collection == id) s.root_collection else s.active_collection}
    var index = 0
    while (index < len(item.objects)^) {
        let object_id = item.objects[index]
        if (not is_linked(updated,object_id)^) { updated = clear_context(updated,object_id) }
        index = index+1
    }
    s = updated
    return true
}

pub pn object_select(var s, id, selected = true) bool^ {
    let obj = data_get(s,id,'object')^
    if (not (selected is bool) or not is_linked(s,obj.id)^)
        raise error("blender: selection requires a linked object and a boolean")
    let others = [for (item in s.selected where item != obj.id) item]
    s = {*:s,selected:if (selected) [*others,obj.id] else others}
    return true
}

pub pn set_active_object(var s, id) bool^ {
    if (id != null and not is_linked(s,data_get(s,id,'object')^.id)^)
        raise error("blender: active object must be linked")
    s = {*:s,active_object:id}
    return true
}

pub pn select_all(var s, action = 'toggle') symbol^ {
    let objects = [for (obj in data_blocks(s,'object') where is_linked(s,obj.id)^) obj.id]
    let op = if (action == 'toggle') (if (len(s.selected)^ > 0) 'deselect' else 'select') else action
    if (op != 'select' and op != 'deselect' and op != 'invert')
        raise error("blender: expected select, deselect, invert or toggle")
    s = {*:s, selected:if (op == 'select') objects else if (op == 'deselect') []
        else [for (id in objects where not contains(s.selected,id)^) id]}
    return 'finished'
}

fn check_parent(s, parent, child, depth) bool^ {
    if (parent == null) true
    else if (parent == child or depth >= 48) raise error("blender: cyclic or too deep object hierarchy")
    else check_parent(s,data_get(s,parent,'object')^.parent,child,depth+1)^
}

pub pn object_set_parent(var s, id, parent) bool^ {
    let obj = data_get(s,id,'object')^
    let checked = check_parent(s,parent,id,0)^
    put_block(s,{*:obj,parent:parent})
    return checked
}

pub pn object_set_transform(var s, id, location = null, rotation = null, scale = null) bool^ {
    let obj = data_get(s,id,'object')^
    if (not all([for (v in [location,rotation,scale]) v == null or transforms.vector(v,3)]))
        raise error("blender: expected finite location, XYZ rotation and scale triplets")
    put_block(s,{*:obj,location:if (location == null) obj.location else location,
        rotation:if (rotation == null) obj.rotation else rotation, scale:if (scale == null) obj.scale else scale})
    return true
}

pub pn object_set_visibility(var s, id, hide_render = null, hide_viewport = null) bool^ {
    let obj = data_get(s,id,'object')^
    if ((hide_render != null and not (hide_render is bool)) or
        (hide_viewport != null and not (hide_viewport is bool)))
        raise error("blender: expected boolean visibility flags")
    put_block(s,{*:obj,hide_render:if (hide_render == null) obj.hide_render else hide_render,
        hide_viewport:if (hide_viewport == null) obj.hide_viewport else hide_viewport})
    return true
}

fn local_matrix(obj) array^ {
    // Blender's default XYZ Euler applies X first to column vectors.
    let x = transforms.matrix(ZERO,[obj.rotation[0],0,0],UNIT)^
    let y = transforms.matrix(ZERO,[0,obj.rotation[1],0],UNIT)^
    let z = transforms.matrix(obj.location,[0,0,obj.rotation[2]],UNIT)^
    let rotation = transforms.multiply(z,transforms.multiply(y,x)^)^;
    [for (c in 0 to 3) for (r in 0 to 3) rotation[c*4+r] * (if (c < 3) obj.scale[c] else 1)]
}

fn world_matrix(s, obj, depth) array^ {
    let checked = if (depth >= 64) raise error("blender: object hierarchy exceeds export depth")
    let local = local_matrix(obj)^;
    if (obj.parent == null) local
    else transforms.multiply(world_matrix(s,data_get(s,obj.parent,'object')^,depth+1)^,local)^
}

pub fn object_matrix_world(s, id) array^ => world_matrix(s,data_get(s,id,'object')^,0)^

pub pn object_remove(var s, id, do_unlink = true) bool^ {
    let obj = data_get(s,id,'object')^
    let objects = data_blocks(s,'object')
    let children = [for (child in objects where child.parent == obj.id) child]
    let operands = [for (owner in objects where owner.id != id and uses_boolean_operand(owner,id)^) owner.id]
    if (not (do_unlink is bool) or (not do_unlink and (is_linked(s,id)^ or len(children) > 0 or len(operands) > 0)))
        raise error("blender: object still has users")
    var blocks = {}
    let items = [for (key,item in s.blocks where item != null and item.id != id) item]
    var i = 0
    while (i < len(items)) {
        let item = items[i]
        blocks[item.id] = if (item.kind == 'object') {
                let parent = if (item.parent == id) null else item.parent
                let modifiers = if (not contains(operands,item.id)^) item.modifiers
                    else [for (modifier in item.modifiers)
                        if (modifier.kind == 'boolean' and modifier.settings.operand == id)
                            {*:modifier,settings:{*:modifier.settings,operand:null}} else modifier];
                if (parent == item.parent and modifiers == item.modifiers) item else {*:item,parent:parent,modifiers:modifiers}
            }
            else if (item.kind == 'collection' and contains(item.objects,id)^) {*:item,objects:[for (o in item.objects where o != id) o]}
            else item
        i = i+1
    }
    s = clear_context({*:s,blocks:blocks},id)
    return true
}

pub pn mesh_remove(var s, id) bool^ {
    if (len(mesh_users(s,id)^) > 0) raise error("blender: mesh still has users")
    s = {*:s,blocks:{*:s.blocks,[id]:null}}
    return true
}

pub pn primitive_cube_add(var s, size = 2.0, location = [0,0,0]) string^ {
    if (not transforms.numeric(size)^ or size <= 0 or not transforms.vector(location,3)^)
        raise error("blender: expected a positive cube size and finite location")
    let h = size/2.0
    let vertices = [[0-h,0-h,0-h],[h,0-h,0-h],[h,h,0-h],[0-h,h,0-h],
        [0-h,0-h,h],[h,0-h,h],[h,h,h],[0-h,h,h]]
    let faces = [[3,2,1,0],[4,5,6,7],[0,1,5,4],[1,2,6,5],[2,3,7,6],[3,0,4,7]]
    var updated = s
    let mesh = mesh_new(updated,"Cube")^
    mesh_from_pydata(updated,mesh,vertices,[],faces)^
    let id = object_new(updated,"Cube",mesh)^
    object_set_transform(updated,id,location)^
    collection_link(updated,active_collection(updated),id)^
    s = {*:updated, active_object:id, selected:[id]}
    return id
}

pub fn object_modifiers(s, id) array^ => data_get(s,id,'object')^.modifiers

pub pn modifier_new(var s, object_id, kind, settings = {}) string^ {
    let obj = data_get(s,object_id,'object')^
    if (obj.mesh == null or len(obj.modifiers)^ >= 64) raise error("blender: modifier needs a mesh and a free stack slot")
    let opts = evaluation.options(kind,settings)^
    let checked = if (kind == 'boolean' and opts.operand != null) modifier_operand(s,obj,opts)^
    let id = uuid()^
    put_block(s,{*:obj,modifiers:[*obj.modifiers,{id:id,kind:kind,enabled:true,settings:opts}]})
    return id
}

fn modifier_index(stack, id) int^ {
    let found = [for (i,m in stack where m.id == id) i][0];
    if (found == null) raise error("blender: modifier does not belong to the object") else found
}

pub pn modifier_set(var s, object_id, id, settings = null, enabled = null) bool^ {
    let obj = data_get(s,object_id,'object')^
    let position = modifier_index(obj.modifiers,id)^
    let entry = obj.modifiers[position]
    if (settings != null and not (settings is map)) raise error("blender: expected modifier settings")
    if (enabled != null and not (enabled is bool)) raise error("blender: expected a modifier enabled flag")
    let opts = if (settings == null) entry.settings else evaluation.options(entry.kind,{*:entry.settings,*:settings})^
    let checked = if (entry.kind == 'boolean' and opts.operand != null) modifier_operand(s,obj,opts)^
    let updated = {*:entry,settings:opts,enabled:if (enabled == null) entry.enabled else enabled}
    put_block(s,{*:obj,modifiers:[for (i,m in obj.modifiers) if (i == position) updated else m]})
    return true
}

pub pn modifier_move(var s, object_id, id, position) bool^ {
    let obj = data_get(s,object_id,'object')^
    let previous = modifier_index(obj.modifiers,id)^
    let stack = obj.modifiers
    if (not (position is int) or position < 0 or position >= len(stack)^)
        raise error("blender: modifier position is out of range")
    let rest = [for (i,m in stack where i != previous) m]
    let reordered = [*[for (i,m in rest where i < position) m],stack[previous],
        *[for (i,m in rest where i >= position) m]]
    put_block(s,{*:obj,modifiers:reordered})
    return true
}

pub pn modifier_remove(var s, object_id, id) bool^ {
    let obj = data_get(s,object_id,'object')^
    let index = modifier_index(obj.modifiers,id)^
    put_block(s,{*:obj,modifiers:[for (i,m in obj.modifiers where i != index) m]})
    return true
}

fn modifier_operand(s, obj, opts) map^ {
    let operand = data_get(s,opts.operand,'object')^
    let checked = if (operand.mesh == null or operand.id == obj.id)
        raise error("blender: Boolean operand must be another mesh object");
    operand
}

fn resolve_object(s, obj, previous, completed, ancestors) map^ {
    if (completed[obj.id] != null) { return completed }
    let checked = if (contains(ancestors,obj.id)^)
        raise error("blender: cyclic modifier dependencies: " ++ join([*ancestors,obj.id]," -> ")^)
        else if (len(ancestors) >= 48) raise error("blender: modifier dependency depth exceeds 48 objects")
    let mesh = data_get(s,obj.mesh,'mesh')^
    let enabled = [for (modifier in obj.modifiers where modifier.enabled and
        (modifier.kind != 'boolean' or modifier.settings.operand != null)) modifier]
    var resolved = completed
    var index = 0
    var sequence = {}
    while (index < len(enabled)) {
        let modifier = enabled[index]
        let key = string(index)
        if (modifier.kind == 'boolean') {
            let operand = modifier_operand(s,obj,modifier.settings)^
            resolved = resolve_object(s,operand,previous,resolved,[*ancestors,obj.id])^
            let inverse = transforms.inverse(object_matrix_world(s,obj.id)^)^
            let relative = transforms.multiply(inverse,object_matrix_world(s,operand.id)^)^
            sequence[key] = {kind:modifier.kind,settings:modifier.settings,operand:resolved[operand.id].result,matrix:relative}
        } else {
            sequence[key] = {kind:modifier.kind,settings:modifier.settings}
        }
        index = index+1
    }
    let steps = [for (entry_key,entry in sequence) entry]
    let result = evaluation.resolve(mesh,steps,if (previous == null) null else previous[obj.id])^
    return {*:resolved,[obj.id]:result}
}

pub pn modifier_apply(var s, object_id, id, make_single_user = false) bool^ {
    let obj = data_get(s,object_id,'object')^
    let index = modifier_index(obj.modifiers,id)^
    if (obj.mesh == null or index != 0 or not obj.modifiers[index].enabled)
        raise error("blender: apply requires the first modifier of a mesh object to be enabled")
    if (not (make_single_user is bool))
        raise error("blender: expected a make_single_user flag")
    let shared = len(mesh_users(s,obj.mesh)^)^ > 1
    if (shared and not make_single_user)
        raise error("blender: apply requires a single-user mesh")
    let entry = obj.modifiers[0]
    let graph = resolve_object(s,{*:obj,modifiers:[entry]},null,{},[])^
    let mesh = data_get(s,obj.mesh,'mesh')^
    let baked = graph[object_id].result
    let updated = {*:mesh,geometry:baked.geometry,materials:baked.materials}
    // Publish the new mesh and remaining stack together, including when a
    // distinct data-block is needed to leave other mesh users untouched.
    var staged = s
    let mesh_id = if (shared) add_block(staged,'mesh',mesh.name,updated)^ else mesh.id
    if (not shared) { put_block(staged,updated) }
    put_block(staged,{*:obj,data:mesh_id,mesh:mesh_id,modifiers:[for (i,m in obj.modifiers where i > 0) m]})
    s = staged
    return true
}

fn evaluated_meshes(s, objects, previous) map^ {
    let meshes = [for (obj in objects where obj.mesh != null) obj]
    var index = 0
    var completed = {}
    while (index < len(meshes)) {
        completed = resolve_object(s,meshes[index],previous,completed,[])^
        index = index+1
    }
    return completed
}

pub pn depsgraph(s, prior = null) map^ {
    let objects = data_blocks(s,'object')
    let evaluated = evaluated_meshes(s,objects,if (prior == null) null else prior.meshes)^
    return {id:uuid()^,authored:s,meshes:evaluated,temporary:{}}
}

pub fn evaluated_get(graph, object_id) map^ {
    let obj = data_get(graph.authored,object_id,'object')^;
    {graph:graph.id,object:obj.id}
}

fn graph_object(graph, evaluated_object) map^ {
    let checked = if (evaluated_object.graph != graph.id) raise error("blender: evaluated object belongs to an older graph");
    data_get(graph.authored,evaluated_object.object,'object')^
}

pub fn evaluated_geometry(graph, evaluated_object) any^ {
    let obj = graph_object(graph,evaluated_object)^;
    if (obj.mesh == null) null else graph.meshes[obj.id].result.geometry
}

pub fn evaluated_uv_layers(graph, evaluated_object) map^ {
    let data = evaluated_geometry(graph,evaluated_object)^;
    if (data == null) raise error("blender: expected an evaluated mesh") else uv.describe(data)^
}

pub fn evaluated_corner_normals(graph, evaluated_object) array^ {
    let data = evaluated_geometry(graph,evaluated_object)^;
    if (data == null) raise error("blender: expected an evaluated mesh")
    else geometry.effective_normals(data)^
}

fn temporary_source(graph, object_or_view) map^ {
    let authored = object_or_view is string;
    {authored:authored,object:if (authored) data_get(graph.authored,object_or_view,'object')^
        else graph_object(graph,object_or_view)^}
}

pub pn to_mesh(var graph, object_or_view) string^ {
    let source = temporary_source(graph,object_or_view)^
    let obj = source.object
    if (obj.mesh == null) raise error("blender: object has no mesh")
    let geometry = if (source.authored) data_get(graph.authored,obj.mesh,'mesh')^.geometry
        else graph.meshes[obj.id].result.geometry
    let id = uuid()^
    graph = {*:graph,temporary:{*:graph.temporary,[id]:{source:obj.id,authored:source.authored,geometry:geometry}}}
    return id
}

pub fn temporary_geometry(graph, id) map^ {
    let entry = if (id is string) graph.temporary[id] else null;
    if (entry == null) raise error("blender: unknown or released temporary mesh") else entry.geometry
}

pub pn to_mesh_clear(var graph, object_or_view) bool^ {
    let source = temporary_source(graph,object_or_view)^
    let kept = map([for (key,entry in graph.temporary where
        entry.source != source.object.id or (entry.authored == true) != source.authored) (string(key)^,entry)])
    graph = {*:graph,temporary:kept}
    return true
}

fn mesh_ray(mesh, ray, limit) any^ {
    var nearest = null
    var distance = limit
    var i = 0
    while (i < len(mesh.triangles)^) {
        let triangle = mesh.triangles[i]
        let a = mesh.vertices[mesh.corners[triangle[0]][0]]
        let b = mesh.vertices[mesh.corners[triangle[1]][0]]
        let c = mesh.vertices[mesh.corners[triangle[2]][0]]
        let hit = vectors.triangle_hit(ray,a,b,c)^
        if (hit != null and hit.distance <= distance and (nearest == null or hit.distance < distance)) {
            distance = hit.distance
            nearest = {distance:distance,index:mesh.corners[triangle[0]][2],
                normal:vectors.cross(vectors.subtract(b,a),vectors.subtract(c,a))}
        }
        i = i+1
    }
    return nearest
}

// Intersect the world-distance interval with each local axis slab.
fn ray_in_bounds(ray, bounds, limit) bool^ {
    var near = 0
    var far = limit
    var axis = 0
    while (axis < 3) {
        let start = ray.origin[axis]
        let speed = ray.direction[axis]
        let low = bounds.low[axis]
        let high = bounds.high[axis]
        if (speed == 0) {
            if (start < low or start > high) { return false }
        } else {
            let a = (low-start)/speed
            let b = (high-start)/speed
            near = max(near,min(a,b))
            far = min(far,max(a,b))
            if (near > far) { return false }
        }
        axis = axis+1
    }
    return true
}

fn native_ray(packed, ray, limit) any^ {
    let hit = math.mesh_triangle_ray(packed,ray.origin,ray.direction,limit)^;
    if (hit == null) null else {index:int(hit[0]),distance:hit[1],normal:[hit[2],hit[3],hit[4]]}
}

fn object_ray(graph, obj, origin, direction, limit) any^ {
    let entry = graph.meshes[obj.id]
    if (entry.bounds == null) { return null }
    let matrix = object_matrix_world(graph.authored,obj.id)^
    // Collapsed instances have no invertible local ray.
    let inverse = transforms.inverse(matrix) ^ {null}
    if (inverse == null) { return null }
    // Keep the world-distance parameter through the inverse transform. A
    // normalized local direction would change that distance under scale.
    let local_dir = [for (r in 0 to 2) sum([for (k in 0 to 2) inverse[k*4+r]*direction[k]])]
    let ray = {origin:transforms.point(inverse,origin)^,direction:local_dir}
    if (not ray_in_bounds(ray,entry.bounds,limit)^) { return null }
    let packed = entry.result.packed;
    let hit = if (packed == null) mesh_ray(entry.result.geometry,ray,limit)^ else native_ray(packed,ray,limit)^
    if (hit == null) { return null }
    let normal = vectors.unit([for (r in 0 to 2)
        sum([for (k in 0 to 2) inverse[r*4+k]*hit.normal[k]])])^
    return {hit:true,object:obj.id,index:hit.index,matrix:matrix,distance:hit.distance,normal:normal,
        location:vectors.add(origin,vectors.times(direction,hit.distance))}
}

pub fn ray_cast(graph, origin, direction, distance = 1.70141e38) map^ {
    let checked = if (not transforms.vector(origin,3) or not transforms.vector(direction,3) or
        not transforms.numeric(distance) or distance < 0 or all([for (v in direction) v == 0]))
        raise error("blender: expected a finite ray, nonzero direction and nonnegative distance")
    let largest = max([for (v in direction) abs(v)])
    let unit = vectors.unit([for (v in direction) float(v)/largest])^
    let objects = [for (obj in data_blocks(graph.authored,'object')^
        where obj.mesh != null and not obj.hide_viewport and is_linked(graph.authored,obj.id)^) obj]
    var nearest = {hit:false,object:null,index:0,location:ZERO,normal:ZERO,
        matrix:[1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1],distance:distance}
    var i = 0
    while (i < len(objects)) {
        let hit = object_ray(graph,objects[i],origin,unit,nearest.distance)^
        if (hit != null and (not nearest.hit or hit.distance < nearest.distance)) { nearest = hit }
        i = i+1
    }
    return nearest
}

fn uv1_channels(material, mesh) array^ {
    [for (key,image in material.images where image != null, let channel = string(key)^,
        let binding = uv.index(mesh,material.uv_maps[channel]))
        if ((if (binding == null) uv.render(mesh) else binding) == 1) channel else null]
}

fn material_binding(s, mesh, slot) map^ {
    let id = mesh.materials[slot];
    if (id == null) {id:"material-default",material:DEFAULT_MATERIAL,second:[]}
    else {
        let material = data_get(s,id,'material')^
        let second = sort([for (channel in uv1_channels(material,mesh.geometry)^ where channel != null) channel]);
        {id:if (len(second) == 0) material.key else material.key ++ "-uv1-" ++ join(second,"_")^,
            material:material,second:second}
    }
}

fn material_element(s, binding) element^ {
    let material = binding.material
    let srgb = [for (c in 0 to 2) color.srgb_from_linear(material.rgba[c])^]
    let maps = map([for (key,image in material.images where image != null)
        (MAP_ATTRIBUTES[string(key)^], data_get(s,image,'image')^.key ++
            (if (contains(binding.second,string(key)^)^) "-uv1" else ""))])
    let emissive = if (material.emissive == null) {} else
        {emissive:color.hex([for (c in material.emissive) color.srgb_from_linear(c)^]),
            'emissive-intensity':material.emissive_strength};
    let surface = material.surface;
    let style = if (surface == null) {} else {
        'normal-scale':surface.normal_strength,'occlusion-strength':surface.occlusion_strength,
        'alpha-cutoff':surface.alpha_cutoff,
        *:(if (surface.alpha_mode == 'auto') {} else {'alpha-mode':surface.alpha_mode}),
        *:(if (surface.use_backface_culling == null) {} else
            {side:if (surface.use_backface_culling) 'front' else 'double'})};
    let pbr = material.principled
    let physical = pbr.ior != null or pbr.transmission_weight != null or pbr.coat_weight != null or pbr.coat_roughness != null
    let coat = if (pbr.coat_weight == null and pbr.coat_roughness == null) {} else
        {clearcoat:if (pbr.coat_weight == null) 0 else pbr.coat_weight,
            'clearcoat-roughness':if (pbr.coat_roughness == null) 0.03 else pbr.coat_roughness}
    let factors = {*:coat,*:(if (pbr.ior == null) {} else {ior:pbr.ior}),
        *:(if (pbr.transmission_weight == null) {} else {transmission:pbr.transmission_weight})};
    scene.material(if (physical) 'physical' else 'standard',{id:binding.id,name:material.name,color:color.hex(srgb),opacity:material.rgba[3],
        metalness:material.metallic,roughness:material.roughness,*:maps,*:emissive,*:style,*:factors})
}

fn used_slots(mesh) array^ {
    if (len(mesh.geometry.triangles)^ == 0) [] else
        if (mesh.geometry.material_indices == null) [0] else unique(mesh.geometry.material_indices)^
}

fn geometry_id(mesh, slot) string^ => mesh.key ++ "-" ++ string(slot)

fn camera_element(data, attrs) element^ {
    let aspect = if (data.aspect == null) 1 else data.aspect
    let vertical = data.sensor_fit == 'vertical' or (data.sensor_fit == 'auto' and aspect < 1)
    let span = if (vertical) 1 else aspect
    let options = {*:attrs,near:data.clip_start,far:data.clip_end};
    if (data.type == 'orthographic')
        <camera type:'orthographic',aspect:aspect,view_height:data.ortho_scale/span,*:options>
    else {
        let sensor = if (data.sensor_fit == 'vertical') data.sensor_height else
            if (data.sensor_width == null) CAMERA_DEFAULTS.sensor_width else data.sensor_width
        let angle = if (data.lens == null) data.angle_y else 2*math.atan(sensor/(2*data.lens*span))
        let framing = if (data.aspect == null and data.lens == null) {} else {aspect:aspect};
        <camera type:'perspective',fov:angle*180/math.pi,*:framing,*:options>
    }
}

fn light_element(data, attrs) element^ {
    let srgb = [for (c in data.rgb) color.srgb_from_linear(c)^];
    // Blender's SPEC exporter converts omnidirectional watts to cd. Radiant
    // takes an intensity with the glTF writer's extra factor of pi removed.
    scene.light('point',{*:attrs,color:color.hex(srgb),intensity:data.energy*683/(4*math.pi*math.pi)})
}

fn build_node(s, obj, objects, meshes, depth, export_keys) element^ {
    let checked = if (depth >= 48) raise error("blender: object hierarchy exceeds export depth")
    let parent_in_scene = obj.parent != null and any([for (p in objects) p.id == obj.parent])
    let authored = if (parent_in_scene) local_matrix(obj)^ else object_matrix_world(s,obj.id)^
    let matrix = transforms.multiply(BASIS,transforms.multiply(authored,INVERSE_BASIS)^)^
    let options = {id:obj.key,name:if (export_keys) obj.key else obj.name,matrix:matrix}
    let children = [for (child in objects where child.parent == obj.id) build_node(s,child,objects,meshes,depth+1,export_keys)^]
    let mesh = meshes[obj.id]
    let slots = if (mesh == null) [] else used_slots(mesh)^
    let data = if (obj.data == null) null else s.blocks[obj.data];
    if (data != null and contains(['camera','light'],data.kind)^) {
        let child_id = obj.key ++ "-" ++ string(data.kind)^
        let local = if (data.kind == 'camera') BASIS else transforms.matrix(ZERO,ZERO,UNIT)^
        let leaf = if (len(children)^ == 0) {*:options,
            matrix:if (data.kind == 'camera') transforms.multiply(BASIS,authored)^ else matrix}
            else {id:child_id,name:if (export_keys) child_id else data.name,matrix:local}
        let attachment = if (data.kind == 'camera') camera_element(data,leaf)^ else light_element(data,leaf)^;
        if (len(children)^ == 0) attachment else scene.group([attachment,*children],options)
    } else if (len(slots) == 0) scene.group(children,options)
    else if (len(slots) == 1 and len(children) == 0)
        scene.mesh(geometry_id(mesh,slots[0])^,material_binding(s,mesh,slots[0])^.id,options)^
    else {
        let draws = [for (slot in slots, let id = obj.key ++ "-mesh-" ++ string(slot)^)
            scene.mesh(geometry_id(mesh,slot)^,material_binding(s,mesh,slot)^.id,
                {id:id,name:if (export_keys) id else obj.name})^];
        scene.group([*draws,*children],options)
    }
}

fn packed_draw(packed, slot) map^ {
    let lanes = math.mesh_triangle_draw(packed,slot)^;
    {positions:lanes[0],normals:lanes[1],uvs:if (len(lanes[2])^ == 0) null else lanes[2],
        uvs1:if (lanes[3] == null or len(lanes[3])^ == 0) null else lanes[3]}
}

fn draw_definition(mesh, slot, id) element^ {
    let b = if (mesh.packed == null or not mesh.geometry.flat) geometry.draw_buffers(mesh.geometry,slot)^
        else packed_draw(mesh.packed,slot)^;
    scene.geometry(b.positions,{id:id,*:(if (b.indices == null) {} else {indices:b.indices}),
        *:(if (b.normals == null) {} else {normals:b.normals}),*:(if (b.uvs == null) {} else {uvs:b.uvs}),
        *:(if (b.uvs1 == null) {} else {uvs1:b.uvs1})})
}

fn build_scene(s, camera, export_keys, evaluated = null, prior_draws = null) map^ {
    let checked = if (camera != null and (not (camera is element) or name(camera) != 'camera' or not (camera.id is string)))
        raise error("blender: preview camera must be a scene camera with an ID")
    let objects = [for (obj in data_blocks(s,'object')
        where is_linked(s,obj.id)^ and (if (export_keys) not obj.hide_render else not obj.hide_viewport)) obj]
    let results = if (evaluated == null) evaluated_meshes(s,objects,null)^ else evaluated
    let by_object = map([for (obj in objects where obj.mesh != null, let entry = results[obj.id], let mesh = entry.result)
        (obj.id,if (len(entry.source.stack) == 0) mesh else {*:mesh,key:obj.key ++ "-evaluated"})])
    let meshes = unique([for (id,mesh in by_object) mesh])
    let draws = [for (mesh in meshes, slot in used_slots(mesh)^, let id = geometry_id(mesh,slot)^,
        let prior = if (prior_draws == null) null else prior_draws[id],
        let reuse = prior != null and prior.source == mesh.geometry)
        {id:id,source:mesh.geometry,reuse:reuse,node:if (reuse) prior.node else draw_definition(mesh,slot,id)^}]
    let definitions = [for (entry in draws) entry.node]
    let bindings = unique([for (mesh in meshes, slot in used_slots(mesh)^, let binding = material_binding(s,mesh,slot)^
        where binding.id != "material-default") binding])
    let materials = [for (binding in bindings) material_element(s,binding)^]
    let textures = unique([for (binding in bindings)
        for (channel,id in binding.material.images where id != null)
        {id:id,second:contains(binding.second,string(channel)^)^}])
    let images = [for (texture in textures, let image = data_get(s,texture.id,'image')^)
        scene.texture(image.src,if (texture.second) {id:image.key ++ "-uv1",'uv-set':1} else {id:image.key})]
    let children = [for (obj in objects where obj.parent == null or not any([for (parent in objects) parent.id == obj.parent]))
        build_node(s,obj,objects,by_object,0,export_keys)^];
    let active = [for (obj in objects where obj.id == s.scene_camera) obj][0]
    let camera_id = if (camera != null) camera.id else if (active == null) null
        else if (any([for (obj in objects) obj.parent == active.id])) active.key ++ "-camera" else active.key;
    let scene_value = scene.scene([scene.resources([*images,material_element(s,{id:"material-default",material:DEFAULT_MATERIAL,second:[]})^,*materials,*definitions]),
        *(if (camera == null) [] else [camera]),*children],
        if (camera_id == null) {} else {camera:camera_id});
    {scene:scene_value,draws:map([for (entry in draws) (entry.id,{source:entry.source,node:entry.node})]),
        reused_geometry:len([for (entry in draws where entry.reuse) entry])}
}

pub fn to_scene(s, camera = null) element^ => build_scene(s,camera,false)^.scene

pub fn evaluated_scene(graph, camera = null) element^ => build_scene(graph.authored,camera,false,graph.meshes)^.scene

pub fn scene_snapshot(graph, camera = null, prior = null) map^ =>
    build_scene(graph.authored,camera,false,graph.meshes,if (prior == null) null else prior.draws)^

pub fn encode_glb(s) binary^ {
    let objects = data_blocks(s,'object')
    let names = map([for (obj in objects) (obj.key,obj.name)]);
    exporter.consolidate(glb.encode(build_scene(s,null,true)^.scene)^,names)^
}
