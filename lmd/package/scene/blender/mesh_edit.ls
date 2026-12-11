import mesh: lambda.scene.blender.mesh
import uv: lambda.scene.blender.uv
import transforms: lambda.scene.transform

fn key(index) string^ => string(index)
fn numeric_key(p) string^ => join([for (x in p) string(if (x == 0) 0.0 else float(x))^],"/")^

fn cell(point, size) array^ => [for (x in point) floor(x/size)^]

fn candidates(point, size, cells) array^ {
    let base = cell(point,size)^;
    [for (dx in -1 to 1, dy in -1 to 1, dz in -1 to 1,
        let list_items = cells[numeric_key([base[0]+dx,base[1]+dy,base[2]+dz])^]
        where list_items != null) for (entry in list_items) entry]
}

fn distance_squared(a,b) number => sum([for (i in 0 to 2) (a[i]-b[i])*(a[i]-b[i])])

// Representatives are surviving vertices in source order. A member is
// eligible only if the surviving representative is within the radius.
fn representatives(vertices, selected, size) map^ {
    let choose = map([for (i in selected) (key(i)^,true)])
    let limit = size*size
    var cells = {}
    var result = {}
    var i = 0
    while (i < len(vertices)) {
        let id = key(i)^
        if (choose[id] == null) {
            result[id] = i
        } else {
            let p = vertices[i]
            let bucket = numeric_key(if (size == 0) p else cell(p,size)^)^
            let group = if (cells[bucket] == null) [] else cells[bucket]
            let nearby = if (size == 0) group else candidates(p,size,cells)^
            let survivors = [for (j in nearby where distance_squared(p,vertices[j])^ <= limit) j]
            if (len(survivors) == 0) {
                cells[bucket] = [*group,i]
                result[id] = i
            } else {
                result[id] = min(survivors)^
            }
        }
        i = i+1
    }
    return result
}

fn kept_faces(source, indices) array^ {
    var start = 0
    var face = 0
    var rows = {}
    var seen = {}
    while (face < len(source.faces)^) {
        let vertices = source.faces[face]
        let resolved = [for (i in vertices) indices[key(i)^]]
        let n = len(resolved)
        let kept = [for (i,v in resolved where i == 0 or resolved[i-1] != v) i]
        let local = [for (i,k in kept where i == 0 or i < len(kept)-1 or resolved[k] != resolved[kept[0]]) k]
        let collapsed = [for (i in local) resolved[i]]
        if (len(collapsed) >= 3 and len(unique(collapsed)) != len(collapsed)) {
            raise error("blender weld: nonadjacent polygon collapse would split a face")
        }
        if (len(collapsed) >= 3) {
            let signature = join([for (i in sort(collapsed)) key(i)^],"/")
            if (seen[signature] == null) {
                seen[signature] = true
                rows[key(face)^] = {face:face,vertices:collapsed,corners:[for (i in local) start+i]}
            }
        }
        start = start+n
        face = face+1
    }
    return [for (i in 0 to face-1, let row = rows[key(i)^] where row != null) row]
}

fn selection(indices, count) array^ {
    if (indices == null) [for (i in 0 to count-1) i]
    else if (not (indices is array) or not all([for (i in indices) i is int and i >= 0 and i < count]))
        raise error("blender: invalid mesh element selection")
    else indices
}

fn selected_set(indices, count) map^ => map([for (i in selection(indices,count)^) (key(i)^,true)])

pub fn translate(source, displacement, indices) map^ {
    let selected = selected_set(indices,len(source.vertices)^)^
    let checked = if (not transforms.vector(displacement,3)^)
        raise error("blender: mesh translation requires three finite coordinates")
    let vertices = [for (i,p in source.vertices) if (selected[key(i)^] == true)
        [for (a in 0 to 2) p[a]+displacement[a]] else p]
    let base = mesh.from_pydata(vertices,source.edges,source.faces,source.flat)^;
    {*:source,vertices:base.vertices,triangles:base.triangles}
}

// BMesh keeps the first loop and reverses the remaining boundary.
fn winding_index(index, count) int => if (index == 0) 0 else count-index

pub fn reverse_faces(source, indices) map^ {
    let selected = selected_set(indices,len(source.faces)^)^
    let flipped = [for (i,face in source.faces) selected[key(i)^] == true]
    let faces = [for (i,face in source.faces) if (flipped[i])
        [for (j,v in face) face[winding_index(j,len(face)^)^]] else face]
    let base = mesh.from_pydata(source.vertices,source.edges,faces,source.flat)^
    let starts = [0,*math.cumsum([for (face in faces) len(face)^])^]
    let order = [for (f,face in faces) for (j,v in face)
        starts[f]+(if (flipped[f]) winding_index(j,len(face)^)^ else j)]
    let normals = if (source.normals == null) null else [for (i,c in order)
        if (flipped[base.corners[i][2]]) [for (x in source.normals[c]) 0-x] else source.normals[c]]
    let updated = {*:source,faces:base.faces,corners:base.corners,triangles:base.triangles,normals:normals};
    uv.remap(updated,source,order)^
}

pub fn delete_faces(source, indices, mode) map^ {
    if (mode != 'faces_only' and mode != 'faces') {
        raise error("blender: face deletion mode must be faces or faces_only")
    }
    let removed = selected_set(indices,len(source.faces)^)^
    let keep_face = [for (i,f in source.faces) removed[key(i)^] != true]
    let parents = [for (i,f in source.faces where keep_face[i]) i]
    let corners = [for (i,c in source.corners where keep_face[c[2]]) i]
    // The FACES context removes only boundary edges and vertices orphaned
    // by this deletion. Previously loose geometry still belongs to the mesh.
    let trim = mode == 'faces'
    let used_edges = if (trim) map([for (i in corners) (key(source.corners[i][1])^,true)]) else {}
    let removed_edges = if (trim) map([for (c in source.corners where not keep_face[c[2]]) (key(c[1])^,true)]) else {}
    let edges = [for (i,e in source.edges, let edge_id = key(i)^
        where not trim or removed_edges[edge_id] != true or used_edges[edge_id] == true) e]
    let used_vertices = if (trim) map([for (e in edges) for (v in e) (key(v)^,true)]) else {}
    let removed_vertices = if (trim) map([for (c in source.corners where not keep_face[c[2]]) (key(c[0])^,true)]) else {}
    let points = [for (i,p in source.vertices, let vertex_id = key(i)^
        where not trim or removed_vertices[vertex_id] != true or used_vertices[vertex_id] == true) i]
    let new_index = map([for (i,old in points) (key(old)^,i)])
    let faces = [for (i in parents) [for (v in source.faces[i]) new_index[key(v)^]]]
    let base = mesh.from_pydata([for (i in points) source.vertices[i]],
        [for (e in edges) [for (v in e) new_index[key(v)^]]],faces,source.flat)^
    let attributes = {*:base,
        normals:if (source.normals == null) null else [for (c in corners) source.normals[c]],
        material_indices:if (source.material_indices == null) null else [for (f in parents) source.material_indices[f]]};
    let remapped = uv.remap(attributes,source,corners)^
    return mesh.copy_face_smooth(remapped,source,parents)^
}

fn reflect(point, axis) array => [for (i,x in point) if (i == axis) 0-x else x]

fn mirror_axis(source, axis, settings) map^ {
    let seam = [for (p in source.vertices) settings.use_mirror_merge and 2*abs(p[axis]) < settings.merge_threshold]
    let added = [for (i,p in source.vertices where not seam[i]) i]
    let count = len(source.vertices)^
    let added_ids = map([for (j,i in added) (key(i)^,count+j)])
    let paired = [for (i,p in source.vertices) if (seam[i]) i else added_ids[key(i)^]]
    let vertices = [*[for (i,p in source.vertices) if (seam[i]) [for (a,x in p) if (a == axis) 0 else x] else p],
        *[for (i in added) reflect(source.vertices[i],axis)]]
    let edges = [*source.edges,*[for (edge in source.edges where not (seam[edge[0]] and seam[edge[1]]))
        [paired[edge[0]],paired[edge[1]]]]]
    let mirrored = [for (i,face in source.faces where not all([for (v in face) seam[v]])) i]
    let faces = [*source.faces,*[for (i in mirrored, let face = source.faces[i])
        [for (j,v in face) paired[face[winding_index(j,len(face)^)^]]]]]
    let base = mesh.from_pydata(vertices,edges,faces,source.flat)^
    let starts = [0,*math.cumsum([for (f in source.faces) len(f)^])^]
    let order = [for (i in mirrored, let face = source.faces[i]) for (j,v in face)
        starts[i]+winding_index(j,len(face)^)^]
    let normals = if (source.normals == null) null else [*source.normals,*[for (j in order) reflect(source.normals[j],axis)]]
    let materials = if (source.material_indices == null) null else [*source.material_indices,
        *[for (i in mirrored) source.material_indices[i]]]
    let faces_with_shading = mesh.copy_face_smooth({*:base,normals:normals,material_indices:materials},source,
        [*[for (i,f in source.faces) i],*mirrored])^
    let layers = [for (layer in uv.layers(source)) {name:layer.name,coords:[*layer.coords,
        *[for (j in order, let p = layer.coords[j])
            [if (settings.use_mirror_u) 1-p[0] else p[0],
             if (settings.use_mirror_v) 1-p[1] else p[1]]]]}];
    if (len(layers) == 0) faces_with_shading else uv.store(faces_with_shading,layers,uv.active(source),uv.render(source))
}

pub fn mirror(source, settings) map^ {
    let x = if (settings.use_axis[0]) mirror_axis(source,0,settings)^ else source
    let y = if (settings.use_axis[1]) mirror_axis(x,1,settings)^ else x;
    if (settings.use_axis[2]) mirror_axis(y,2,settings)^ else y
}

pub pn weld(source, indices, distance) map^ {
    let points = source.vertices
    let count = len(points)^
    if (not transforms.numeric(distance)^ or distance < 0)
        raise error("blender weld: expected a finite nonnegative distance")
    let selected = selection(indices,count)^
    let reps = representatives(points,selected,distance)^
    let survivors = [for (i,p in points where reps[key(i)^] == i) {old:i,point:p}]
    let merged = count-len(survivors)
    if (merged == 0) { return {geometry:source,merged:0,removed_faces:0} }
    let compact = map([for (i,vertex in survivors) (key(vertex.old)^,i)])
    let remap = map([for (i,p in points) (key(i)^,compact[key(reps[key(i)^])^])])
    let faces = kept_faces(source,remap)^
    let edges = unique([for (edge in source.edges, let a = remap[key(edge[0])^], let b = remap[key(edge[1])^]
        where a != b) [min(a,b),max(a,b)]])
    let base = mesh.from_pydata([for (p in survivors) p.point],edges,[for (f in faces) f.vertices],source.flat)^
    let new_mesh = {*:base,
        normals:if (source.normals == null) null else [for (f in faces) for (c in f.corners) source.normals[c]],
        material_indices:if (source.material_indices == null) null else [for (f in faces) source.material_indices[f.face]]}
    let attributed = if (source.uvs == null) new_mesh else
        uv.remap(new_mesh,source,[for (f in faces) for (c in f.corners) c])^
    return {geometry:mesh.copy_face_smooth(attributed,source,[for (f in faces) f.face])^,
        merged:merged,removed_faces:len(source.faces)^-len(faces)}
}

fn face_corners(source) array^ {
    var start = 0
    var face = 0
    var rows = {}
    while (face < len(source.faces)^) {
        let size = len(source.faces[face])^
        rows[key(face)^] = [for (i in start to start+size-1) i]
        start = start+size
        face = face+1
    }
    return [for (i in 0 to face-1) rows[key(i)^]]
}

fn boundary_edges(source, rows, selected) array^ {
    var edges = {}
    var incident = {}
    var index = 0
    while (index < len(source.corners)^) {
        let corner = source.corners[index]
        let edge_key = key(corner[1])^
        let existing = incident[edge_key]
        incident[edge_key] = if (existing == null) {count:1,first:index,last:index}
            else {*:existing,count:existing.count+1,last:index}
        index = index+1
    }
    var face = 0
    while (face < len(selected)) {
        let row = rows[selected[face]]
        var i = 0
        while (i < len(row)^) {
            let loop = row[i]
            let next_loop = row[(i+1)%len(row)^]
            let corner = source.corners[loop]
            let edge_key = key(corner[1])^
            let edge = edges[edge_key]
            let next_vertex = source.corners[next_loop][0]
            let users = incident[edge_key]
            if (users.count > 2 or (edge != null and (edge.shared or edge.a != next_vertex or edge.b != corner[0]))) {
                raise error("blender extrusion: selected region has a nonmanifold or inconsistent edge")
            }
            let wall_loop = if (users.first == loop) users.last else users.first
            let wall_face = source.corners[wall_loop][2]
            let wall_row = rows[wall_face]
            let wall_next = if (wall_loop == wall_row[len(wall_row)^-1]) wall_row[0] else wall_loop+1
            let same_order = source.corners[wall_loop][0] == corner[0]
            edges[edge_key] = if (edge != null) {*:edge,shared:true} else {
                id:corner[1],a:corner[0],b:next_vertex,incident:users.count,face:wall_face,shared:false,
                a_loop:if (same_order) wall_loop else wall_next,b_loop:if (same_order) wall_next else wall_loop}
            i = i+1
        }
        face = face+1
    }
    return [for (id,edge in edges) edge]
}

fn reverse_items(items) array^ => [for (i in 0 to len(items)^-1) items[len(items)^-i-1]]

pub fn extrude(source, faces, displacement) map^ {
    let count = len(source.faces)^
    if (not (faces is array) or len(faces) == 0 or not all([for (i in faces) i is int and i >= 0 and i < count]) or
        not transforms.vector(displacement,3)^ or all([for (x in displacement) x == 0]))
        { raise error("blender extrusion: expected selected polygons and a finite nonzero displacement") }
    let selected = sort(unique(faces))^
    let rows = face_corners(source)^
    let region_edges = boundary_edges(source,rows,selected)^
    let boundary = [for (e in region_edges where not e.shared) e]
    if (len(boundary) == 0) { raise error("blender extrusion: selected region has no boundary") }
    let free = all([for (e in boundary) e.incident == 1])
    if (not free and any([for (e in boundary) e.incident == 1]))
        { raise error("blender extrusion: use wholly attached or wholly free region boundaries") }
    let moved_ids = unique([for (face in selected) for (i in source.faces[face]) i])
    let boundary_vertices = unique([for (edge in boundary) *[edge.a,edge.b]])
    if (not free and len(moved_ids) != len(boundary_vertices))
        { raise error("blender extrusion: attached regions require all edited vertices on the boundary") }
    let projection = [for (i in selected, let n = mesh.polygon_normal(source.vertices,source.faces[i])^)
        sum([for (axis in 0 to 2) n[axis]*displacement[axis]])]
    let outward = all([for (n in projection) n > 0])
    let inward = all([for (n in projection) n < 0])
    if (not outward and (not free or not inward))
        { raise error("blender extrusion: displacement must point through the selected surfaces") }
    let index_by_vertex = map([for (i,v in moved_ids) (key(v)^,len(source.vertices)^+i)])
    let vertices = [*source.vertices,*[for (v in moved_ids) [for (i in 0 to 2) source.vertices[v][i]+displacement[i]]]]
    let retained = [for (i,p in source.faces, let included = contains(selected,i)^,
        let reverse_winding = included and outward where free or not included)
        {face:i,vertices:if (reverse_winding) reverse_items(p)^ else p,
            corners:if (reverse_winding) reverse_items(rows[i])^ else rows[i], reversed:reverse_winding}]
    let caps = [for (i in selected, let cap = [for (v in source.faces[i]) index_by_vertex[key(v)^]])
        {face:i,vertices:if (inward) reverse_items(cap)^ else cap,
            corners:if (inward) reverse_items(rows[i])^ else rows[i],reversed:inward}]
    let walls = [for (e in boundary,
        let wall = [e.a,e.b,index_by_vertex[key(e.b)^],index_by_vertex[key(e.a)^]],
        let corners = [e.a_loop,e.b_loop,e.b_loop,e.a_loop])
        {face:e.face,vertices:if (inward) reverse_items(wall)^ else wall,
            corners:if (inward) reverse_items(corners)^ else corners}]
    let surfaces = [*retained,*caps,*walls]
    let dropped_edges = [for (edge in region_edges where not free and edge.shared) edge.id]
    let base = mesh.from_pydata(vertices,[for (i,e in source.edges where not contains(dropped_edges,i)^) e],
        [for (face in surfaces) face.vertices],source.flat)^
    let normals = if (source.normals == null) null else [
        *[for (f in [*retained,*caps]) for (c in f.corners)
            if (f.reversed)
                [for (x in source.normals[c]) 0-x]
            else source.normals[c]],
        *[for (f in walls) for (i in 0 to 3) [0,0,0]]]
    let materials = if (source.material_indices == null) null else [for (f in surfaces) source.material_indices[f.face]]
    let attributed = {*:base,normals:normals,material_indices:materials}
    let geometry = if (source.uvs == null) attributed else
        uv.remap(attributed,source,[for (f in surfaces) for (c in f.corners) c])^
    let shaded = if (source.flat) geometry else mesh.with_face_smooth(geometry,[
        *[for (f in [*retained,*caps]) mesh.face_smooth(source,f.face)],
        *[for (f in walls) mesh.face_smooth(source,f.face)]])^
    return {geometry:shaded,faces:[for (i,cap in caps) len(retained)+i]}
}

pub fn solidify(source, thickness, offset) map^ {
    if (not transforms.numeric(thickness)^ or thickness <= 0 or not transforms.numeric(offset)^ or abs(offset) > 1)
        { raise error("blender solidify: expected positive thickness and offset within [-1,1]") }
    if (len(source.faces)^ == 0) { raise error("blender solidify: the mesh has no surface") }
    let origin = source.vertices[source.faces[0][0]]
    let normal = mesh.polygon_normal(source.vertices,source.faces[0])^
    let magnitude = sqrt(sum([for (x in normal) x*x]))
    let direction = [for (x in normal) x/magnitude]
    let scale = max([1e-8,*[for (p in source.vertices) sqrt(distance_squared(p,origin)^)]])^
    let planar = all([for (p in source.vertices)
        abs(sum([for (i in 0 to 2) (p[i]-origin[i])*direction[i]])) <= scale*1e-8])
    if (not planar) { raise error("blender solidify: expected one planar surface") }
    let shift = thickness*(offset-1)/2
    let adjusted = {*:source,vertices:[for (p in source.vertices) [for (i in 0 to 2) p[i]+direction[i]*shift]]}
    let faces = [for (i in 0 to len(source.faces)^-1) i]
    let result = extrude(adjusted,faces,[for (x in direction) x*thickness])^
    return result.geometry
}
