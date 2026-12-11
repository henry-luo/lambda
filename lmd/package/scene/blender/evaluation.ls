import topology: lambda.scene.blender.mesh
import mesh_edit: lambda.scene.blender.mesh_edit
import transforms: lambda.scene.transform
import uv: lambda.scene.blender.uv
import vectors: lambda.scene.camera

let DEFAULT_TRIANGULATION = {minimum:4, quad_method:'fixed', ngon_method:'clip'}
let DEFAULT_BOOLEAN = {operand:null,operation:'difference',material_mode:'index'}
let DEFAULT_BEVEL = {width:0.1,segments:1,edge:null,edges:null,use_clamp_overlap:true,loop_slide:true,
    limit_method:'none',angle_limit:0.5235987755982988,material:-1}
let DEFAULT_MIRROR = {use_axis:[true,false,false],use_mirror_merge:true,merge_threshold:0.001,use_mirror_u:false,use_mirror_v:false}
let DEFAULT_SOLIDIFY = {thickness:0.01,offset:-1.0}

fn fields_known(options, fields) bool^ =>
    all([for (key,value in options) contains(fields,string(key)^)^])

fn valid_bevel_edge(edge) bool^ =>
    edge is array and len(edge)^ == 2 and
    all([for (i in edge) i is int and i >= 0 and i <= 4294967295]) and edge[0] != edge[1]

fn valid_bevel_selection(edge, edges) bool^ =>
    if (edge != null) edges == null and valid_bevel_edge(edge)^
    else if (edges == null) true
    else if (not (edges is array) or len(edges)^ > 64 or
        not all([for (pair in edges) valid_bevel_edge(pair)^])) false
    else len(unique([for (pair in edges) sort(pair)^])^)^ == len(edges)^

pub fn options(kind, options) map^ {
    let checked = if (not (options is map)) raise error("blender: expected modifier settings");
    if (kind == 'triangulate') {
        let opts = {*:DEFAULT_TRIANGULATION, *:options};
        if (not fields_known(options,["minimum","quad_method","ngon_method"])^ or
            not (opts.minimum is int) or opts.minimum < 4 or opts.minimum > 256 or
            not contains(['fixed','fixed_alternate'],opts.quad_method)^ or opts.ngon_method != 'clip')
            raise error("blender: unsupported triangulate modifier options")
        else opts
    } else if (kind == 'boolean') {
        let opts = {*:DEFAULT_BOOLEAN, *:options};
        if (not fields_known(options,["operand","operation","material_mode"])^ or (opts.operand != null and not (opts.operand is string)) or
            not contains(['difference','union','intersect'],opts.operation)^ or
            not contains(['index','transfer'],opts.material_mode)^)
            raise error("blender: unsupported Boolean operation, operand or material mode")
        else opts
    } else if (kind == 'bevel') {
        let opts = {*:DEFAULT_BEVEL, *:options};
        if (not fields_known(options,["width","segments","edge","edges","use_clamp_overlap","loop_slide","limit_method","angle_limit","material"])^ or
            not transforms.numeric(opts.width)^ or opts.width <= 0 or
            not (opts.segments is int) or opts.segments < 1 or opts.segments > 32 or not (opts.use_clamp_overlap is bool and opts.loop_slide is bool) or
            not valid_bevel_selection(opts.edge,opts.edges)^ or not contains(['none','angle'],opts.limit_method)^ or
            (opts.limit_method == 'angle' and (opts.edge != null or opts.edges != null)) or
            not transforms.numeric(opts.angle_limit)^ or opts.angle_limit < 0 or opts.angle_limit > math.pi or
            not (opts.material is int) or opts.material < -1)
            raise error("blender: unsupported bevel width, segments, edge selection or material slot")
        else opts
    } else if (kind == 'mirror') {
        let opts = {*:DEFAULT_MIRROR,*:options};
        if (not fields_known(options,["use_axis","use_mirror_merge","merge_threshold","use_mirror_u","use_mirror_v"])^ or
            not (opts.use_axis is array) or len(opts.use_axis)^ != 3 or not all([for (a in opts.use_axis) a is bool]) or
            not all([for (b in [opts.use_mirror_merge,opts.use_mirror_u,opts.use_mirror_v]) b is bool]) or
            not transforms.numeric(opts.merge_threshold)^ or opts.merge_threshold < 0)
            raise error("blender: invalid Mirror axes, seam merge threshold or UV flags")
        else opts
    } else if (kind == 'solidify') {
        let opts = {*:DEFAULT_SOLIDIFY,*:options};
        if (not fields_known(options,["thickness","offset"])^ or not transforms.numeric(opts.thickness)^ or
            opts.thickness <= 0 or not transforms.numeric(opts.offset)^ or abs(opts.offset) > 1)
            raise error("blender: Solidify requires positive thickness and offset within [-1,1]")
        else opts
    } else raise error("blender: unsupported modifier")
}

fn source_slot(mesh, face) int => if (mesh.geometry.material_indices == null) 0 else mesh.geometry.material_indices[face]

fn resolved_slots(target, cutter, result, transfer) map^ {
    let used = if (not transfer) [] else unique([for (i,face in result[2],
        let id = cutter.materials[source_slot(cutter,face)] where result[3][i] != 0 and id != null and not contains(target.materials,id)^) id])
    let materials = [*(if (transfer and len(target.materials)^ == 0 and len(used) > 0) [null] else target.materials), *used]
    let indices = [for (i,face in result[2], let own = result[3][i] == 0,
        let slot = source_slot(if (own) target else cutter,face),
        let id = if (transfer and not own) cutter.materials[slot] else null,
        let mapped = if (id == null) null else [for (j,material in materials where id == material) j][0])
        if (mapped != null) mapped else if (slot < len(target.materials)^) slot else 0];
    {materials:materials,indices:indices}
}

// Preserve the kernel's typed lanes for draw compilation and picking. The
// public geometry still carries editable vertices, edges, faces and corners.
fn native_mesh(target, result, materials, slots, normals, names, uv_source) map^ {
    let zero = if (len(names)^ == 0 or len(result[1])^ == 0) [] else
        (if (len(result[4])^ == 0 or (len(names) == 2 and result[6] == null)) [for (i in result[1]) *[0.0,0.0]] else [])
    let first = if (len(result[4])^ == 0) zero else result[4]
    let second = if (len(names) < 2) [] else if (result[6] == null) zero else result[6]
    let packed = [result[0],result[1],slots,if (len(first)^ == 0) null else first,
        if (len(normals)^ == 0) null else normals,*(if (len(second)^ == 0) [] else [second])]
    let geometry = topology.from_native_triangles(result[0],result[1],slots,normals)^
    let layers = [for (i,name in names, let lane = if (i == 0) first else second)
        {name:name,coords:[for (j in 0 to len(lane)^ div 2-1) [lane[2*j],lane[2*j+1]]]}];
    {*:target,materials:materials,packed:packed,
        geometry:if (len(layers) == 0) geometry else uv.store(geometry,layers,uv.active(uv_source),uv.render(uv_source))}
}

fn boolean_mesh(target, stage) map^ {
    let cutter = stage.operand
    let op = if (stage.settings.operation == 'difference') 0 else if (stage.settings.operation == 'union') 1 else 2
    let target_names = uv.names(target.geometry)
    let names = unique([*target_names,*uv.names(cutter.geometry)])^
    let uv_source = if (len(target_names)^ == 0) cutter.geometry else target.geometry
    let checked = if (len(names) > uv.LIMIT) raise error("blender: Boolean result would exceed two UV layers")
    let result = math.mesh_boolean(topology.native_triangles(target.geometry,null,names)^,
        topology.native_triangles(cutter.geometry,stage.matrix,names)^,op)^
    let materials = resolved_slots(target,cutter,result,stage.settings.material_mode == 'transfer')^;
    let evaluated = native_mesh(target,result,materials.materials,materials.indices,result[5],names,uv_source)^;
    if (target.geometry.flat and cutter.geometry.flat) evaluated
    else {
        let flags = [for (i,face in result[2])
            topology.face_smooth(if (result[3][i] == 0) target.geometry else cutter.geometry,face)];
        {*:evaluated,geometry:topology.with_face_smooth(evaluated.geometry,flags)^}
    }
}

fn angle_edges(source, angle) array^ {
    let normals = [for (face in source.faces) vectors.unit(topology.polygon_normal(source.vertices,face)^)^]
    var incident = {}
    var i = 0
    let corner_count = len(source.corners)^
    while (i < corner_count) {
        let corner = source.corners[i]
        let key = string(corner[1])^
        let faces = incident[key]
        if (faces == null) {
            incident[key] = [corner[2]]
        } else if (len(faces)^ < 3) {
            incident[key] = [*faces,corner[2]]
        }
        i = i+1
    }
    // Blender excludes edges at the limit with a small angular margin.
    let limit = math.cos(min(math.pi,angle+0.000000175)^);
    [for (i,edge in source.edges, let faces = incident[string(i)^]
        where faces != null and len(faces)^ == 2 and vectors.dot(normals[faces[0]],normals[faces[1]])^ < limit) edge]
}

fn bevel_mesh(target, stage) map^ {
    let settings = stage.settings
    let by_angle = settings.limit_method == 'angle'
    let selected = if (by_angle) angle_edges(target.geometry,settings.angle_limit)^
        else if (settings.edge == null) settings.edges else [settings.edge]
    let edges = if (by_angle and len(selected)^ > 0 and len(selected) == len(target.geometry.edges)^) null else selected;
    if ((edges != null and len(edges)^ == 0) or len(target.geometry.vertices)^ == 0) target
    else {
        let checked = if (target.geometry.normals != null or not target.geometry.flat)
            raise error("blender: bevel currently supports flat meshes without custom normals")
        let profile = if (edges == null) [settings.segments,settings.use_clamp_overlap]
            else [settings.segments,settings.use_clamp_overlap,[for (pair in edges) for (vertex in pair) vertex]]
        let result = math.mesh_bevel(topology.native_polygons(target.geometry,settings.loop_slide != false)^,settings.width,profile)^
        let generated = if (settings.material == null or settings.material < 0 or len(target.materials)^ == 0) null
            else min(settings.material,len(target.materials)^-1)^
        let face_indices = [for (i,face in result[2])
            if (generated != null and result[3][i] == 1) generated else source_slot(target,face)];
        native_mesh(target,result,target.materials,face_indices,[],uv.names(target.geometry),target.geometry)^
    }
}

fn stage_fold(mesh, stack, index) map^ {
    if (index == len(stack)) mesh
    else {
        let modifier = stack[index]
        let next = if (modifier.kind == 'boolean') boolean_mesh(mesh,modifier)^
            else if (modifier.kind == 'bevel') bevel_mesh(mesh,modifier)^
            else if (modifier.kind == 'mirror') {*:mesh,packed:null,geometry:mesh_edit.mirror(mesh.geometry,modifier.settings)^}
            else if (modifier.kind == 'solidify') {*:mesh, packed:null,
                geometry:mesh_edit.solidify(mesh.geometry,modifier.settings.thickness,modifier.settings.offset)^} else
            {*:mesh, packed:null, geometry:topology.triangulate_modifier(mesh.geometry,modifier.settings)^};
        stage_fold(next,stack,index+1)^
    }
}

fn surface_bounds(mesh) map^ {
    let coords = [for (a in 0 to 2) [for (p in mesh.geometry.vertices) p[a]]];
    {low:[for (c in coords) min(c)^], high:[for (c in coords) max(c)^]}
}

pub fn resolve(mesh, stack, previous = null) map^ {
    let authored = {mesh:mesh,stack:stack}
    let cached = previous != null and authored == previous.source;
    if (cached) previous
    else {
        let result = if (mesh == null or len(stack) == 0) mesh else stage_fold(mesh,stack,0)^
        let bounds = if (result == null or len(result.geometry.triangles)^ == 0) null else surface_bounds(result)^;
        {source:authored,result:result,bounds:bounds}
    }
}
