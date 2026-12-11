import transforms: lambda.scene.transform
import uv_layers: lambda.scene.blender.uv

let MAX_VERTICES = 262144
let MAX_FACE_CORNERS = 256
let MAX_CORNERS = 1572864

pub fn empty() map => {vertices: [], edges: [], faces: [], corners: [], triangles: [], flat: true, uvs: null, normals: null, material_indices: null}

fn index_valid(value, count) bool => value is int and value >= 0 and value < count
fn edge_key(a, b) string^ => string(min(a,b))^ ++ "/" ++ string(max(a,b))^

pub fn polygon_normal(vertices, face) array^ {
    // Newell's normal works even when the first three corners are collinear.
    let n = len(face);
    [for (axis in 0 to 2, let u = (axis+1)%3, let v = (axis+2)%3)
        sum([for (i in 0 to n-1, let a = vertices[face[i]], let b = vertices[face[(i+1)%n]])
            (a[u]-b[u])*(a[v]+b[v])])]
}

pub fn from_pydata(vertices, edges, faces, flat) map^ {
    let arrays = if (not (vertices is array and edges is array and faces is array and flat is bool))
        raise error("blender: expected vertex, edge and polygon arrays and a shade_flat flag")
    let count = len(vertices)^
    let bounds = if (count > MAX_VERTICES or len(edges)^ > MAX_CORNERS or len(faces)^ > MAX_CORNERS div 3)
        raise error("blender: mesh size exceeds the geometry limit")
    let checked_points = if (not all([for (p in vertices) transforms.vector(p,3)]))
        raise error("blender: each vertex requires three finite coordinates")
    let checked_edges = if (not all([for (e in edges) e is array and len(e) == 2 and index_valid(e[0],count) and
            index_valid(e[1],count) and e[0] != e[1]]))
        raise error("blender: invalid edge")
    let checked_faces = if (not all([for (f in faces) f is array and len(f) >= 3 and len(f) <= MAX_FACE_CORNERS and
            all([for (v in f) index_valid(v,count)]) and len(unique(f)^) == len(f)]))
        raise error("blender: invalid polygon indices or corner count")
    let corners_limit = if (sum([for (f in faces) len(f)]) > MAX_CORNERS)
        raise error("blender: mesh corner count exceeds the geometry limit")

    let provided = [for (e in edges) edge_key(e[0],e[1])^]
    let checked_duplicate = if (len(unique(provided)) != len(provided))
        raise error("blender: duplicate edge")
    let loops = [for (f,face in faces) for (i,a in face, let b = face[(i+1)%len(face)^])
        {key:edge_key(a,b)^,vertex:a,other:b,face:f}]
    let order = unique([*provided,*[for (loop in loops) loop.key]])
    let refs = map([for (i,k in order) (k,i)])
    let edge_data = map([*[for (loop in loops) (loop.key,[loop.vertex,loop.other])],
        *[for (i,e in edges) (provided[i],e)]])
    let offsets = [0, *math.cumsum([for (face in faces) len(face)^])^]
    let positions = [for (p in vertices) for (coord in p) coord]
    let triangle_lanes = math.mesh_tessellate(positions,[for (loop in loops) loop.vertex],offsets)^
    let triangles = triplets(triangle_lanes)^
    let corners = [for (loop in loops) [loop.vertex,refs[loop.key],loop.face]];
    {vertices:vertices,edges:[for (id in order) edge_data[id]],faces:faces,corners:corners,
        triangles:triangles,flat:flat,uvs:null,normals:null,material_indices:null}
}

pub fn basis_point(p) array => [p[0],p[2],0-p[1]]

pub fn face_smooth(mesh, face) bool =>
    if (mesh.smooth_faces == null) not mesh.flat else mesh.smooth_faces[face]

pub fn with_face_smooth(mesh, flags) map^ {
    let smooth = any(flags)
    let mixed = smooth and not all(flags);
    {*:mesh,flat:not smooth,smooth_faces:if (mixed) flags else null}
}

pub fn copy_face_smooth(mesh, source, parents) map^ =>
    if (source.smooth_faces == null) mesh else
        with_face_smooth(mesh,[for (face in parents) face_smooth(source,face)])^

fn modifier_faces(mesh, settings) array^ {
    var first_corner = 0
    var first_triangle = 0
    var face_index = 0
    var rows = {}
    while (face_index < len(mesh.faces)^) {
        let size = len(mesh.faces[face_index])^
        let corner_ids = [for (i in first_corner to first_corner+size-1) i]
        let triangles = if (size == 4) (
            if (settings.quad_method == 'fixed') [[corner_ids[0],corner_ids[1],corner_ids[2]],
                [corner_ids[0],corner_ids[2],corner_ids[3]]]
            else [[corner_ids[0],corner_ids[1],corner_ids[3]],[corner_ids[1],corner_ids[2],corner_ids[3]]])
            else [for (i in first_triangle to first_triangle+size-3) mesh.triangles[i]]
        rows[string(face_index)] = if (size >= settings.minimum) triangles else [corner_ids]
        first_corner = first_corner+size
        first_triangle = first_triangle+size-2
        face_index = face_index+1
    }
    return [for (i in 0 to len(mesh.faces)^-1) for (corners in rows[string(i)]) corners]
}

pub fn triangulate_modifier(mesh, settings) map^ {
    if (not any([for (face in mesh.faces) len(face)^ >= settings.minimum])) { return mesh }
    let source = modifier_faces(mesh,settings)^
    let faces = [for (corners in source) [for (corner in corners) mesh.corners[corner][0]]]
    var edge_ids = map([for (i,edge in mesh.edges) (edge_key(edge[0],edge[1])^,i)])
    var appended = {}
    var next_edge = len(mesh.edges)^
    var row_data = {}
    var row = 0
    var corner_start = 0
    var source_start = 0
    while (row < len(faces)) {
        let face = faces[row]
        let old_corners = source[row]
        let size = len(face)^
        var i = 0
        while (i < size) {
            let a = face[i]
            let b = face[(i+1)%size]
            let key = edge_key(a,b)^
            if (edge_ids[key] == null) {
                edge_ids[key] = next_edge
                appended[key] = [a,b]
                next_edge = next_edge+1
            }
            i = i+1
        }
        let corners = [for (j,a in face) [a,edge_ids[edge_key(a,face[(j+1)%size])^],row]]
        let original_face = mesh.corners[old_corners[0]][2]
        let triangles = if (size == 3) [[corner_start,corner_start+1,corner_start+2]] else
            [for (j in source_start to source_start+size-3)
                [for (c in mesh.triangles[j]) c-old_corners[0]+corner_start]]
        row_data[string(row)] = {corners:corners,triangles:triangles,face:original_face}
        if (row+1 == len(faces) or original_face != mesh.corners[source[row+1][0]][2]) {
            source_start = source_start+len(mesh.faces[original_face])^-2
        }
        corner_start = corner_start+size
        row = row+1
    }
    let order = [for (i in 0 to len(faces)-1) row_data[string(i)]]
    let normals = if (mesh.normals == null) null else [for (face in source) for (corner in face) mesh.normals[corner]]
    let slots = if (mesh.material_indices == null) null else [for (entry in order) mesh.material_indices[entry.face]]
    let result = {*:mesh, faces:faces, corners:[for (entry in order) for (corner in entry.corners) corner],
        triangles:[for (entry in order) for (triangle in entry.triangles) triangle],
        edges:[*mesh.edges,*[for (key,edge in appended) edge]],normals:normals,material_indices:slots}
    let attributed = if (mesh.uvs == null) result else
        uv_layers.remap(result,mesh,[for (face in source) for (corner in face) corner])^
    return copy_face_smooth(attributed,mesh,[for (entry in order) entry.face])^
}

fn normalized(n, fallback) array^ {
    let length = sqrt(sum([for (x in n) x*x]));
    if (length > 0) [for (x in n) x/length] else fallback
}

fn automatic_normals(mesh) map^ {
    let positions = [for (p in mesh.vertices) for (x in p) x]
    let offsets = [0,*math.cumsum([for (face in mesh.faces) len(face)^])^]
    let flags = [for (i,face in mesh.faces) if (face_smooth(mesh,i)) 1 else 0]
    let lanes = math.mesh_polygon_normals([positions,[for (c in mesh.corners) c[0]],
        [for (c in mesh.corners) c[1]],offsets,flags])^;
    {corners:triplets(lanes[0])^,points:triplets(lanes[1])^}
}

pub fn effective_normals(mesh) array^ {
    let automatic = automatic_normals(mesh)^.corners;
    if (mesh.normals == null) automatic else [for (i,n in mesh.normals) normalized(n,automatic[i])^]
}

pub fn draw_buffers(mesh, slot) map^ {
    let triangles = if (mesh.material_indices == null) mesh.triangles else
        [for (tri in mesh.triangles where mesh.material_indices[mesh.corners[tri[0]][2]] == slot) tri]
    if (len(triangles) == 0) { return {} }
    let positions = [for (p in mesh.vertices) basis_point(p)]
    let automatic = if (mesh.flat) null else automatic_normals(mesh)^
    if (automatic != null and mesh.smooth_faces == null and
            mesh.uvs == null and mesh.normals == null and mesh.material_indices == null) {
        return {positions:[for (p in positions) for (x in p) x],
            normals:[for (n in automatic.points) for (x in basis_point(n)^) x],
            indices:[for (tri in triangles) for (i in tri) mesh.corners[i][0]]}
    }

    // A material or UV boundary can split render vertices without changing
    // the authored corner fan used to calculate their normals.
    let corner_normals = if (automatic != null) [for (n in automatic.corners) basis_point(n)] else
        [for (face in mesh.faces, let n = normalized(basis_point(polygon_normal(mesh.vertices,face)^),[0,1,0])^)
            for (corner in face) n]
    let order = [for (tri in triangles) for (i in tri) i]
    let checked = if (len(order) > MAX_VERTICES) raise error("blender: expanded mesh exceeds the render vertex limit")
    let normals = if (mesh.normals != null)
        [for (i,n in mesh.normals) normalized(basis_point(n),corner_normals[i])^] else corner_normals
    return {positions: [for (i in order) for (x in positions[mesh.corners[i][0]]) x],
        normals: [for (i in order) for (x in normals[i]) x],
        *:(if (mesh.uvs == null) {} else {uvs: [for (i in order) for (x in mesh.uvs[i]) x]}),
        *:(if (mesh.uvs1 == null) {} else {uvs1: [for (i in order) for (x in mesh.uvs1[i]) x]})}
}

pub fn native_triangles(mesh, matrix = null, names = null) array^ {
    let reverse = matrix != null and transforms.determinant(matrix)^ < 0
    let vertices = [for (p in mesh.vertices) for (x in p) x]
    let coordinates = if (matrix == null or len(vertices) == 0) vertices else transforms.points(matrix,vertices)^
    let triangles = if (reverse) [for (tri in mesh.triangles) [tri[0],tri[2],tri[1]]] else mesh.triangles
    let indices = [for (tri in triangles) for (corner in tri) mesh.corners[corner][0]]
    let faces = [for (tri in triangles) mesh.corners[tri[0]][2]]
    let aligned = if (names == null) [mesh.uvs,mesh.uvs1] else uv_layers.aligned(mesh,names)
    let uvs = [for (layer in aligned) if (layer == null) null else
        [for (tri in triangles) for (corner in tri) for (c in layer[corner]) c]]
    let inverse = if (matrix != null and mesh.normals != null) transforms.inverse(matrix)^ else null
    let normals = if (mesh.normals == null) null else [for (tri in triangles) for (corner in tri, let n = mesh.normals[corner])
        for (i in 0 to 2) if (inverse == null) n[i] else sum([for (j in 0 to 2) inverse[4*i+j]*n[j]])];
    [coordinates,indices,faces,uvs[0],normals,uvs[1]]
}

fn triplets(flat) array^ => [for (i in 0 to (len(flat) div 3)-1)
    [flat[3*i],flat[3*i+1],flat[3*i+2]]]

pub fn from_native_triangles(positions, indices, material_indices, normals) map^ {
    let vertices = triplets(positions)^
    let faces = triplets(indices)^
    let topology = math.mesh_triangle_edges(indices,len(vertices)^)^
    let endpoints = topology[0]
    let corner_edges = topology[1]
    let edges = [for (i in 0 to (len(endpoints)^ div 2)-1) [endpoints[2*i],endpoints[2*i+1]]]
    let corners = [for (i,vertex in indices) [vertex,corner_edges[i],i div 3]]
    let triangles = [for (i in 0 to len(faces)-1) [i*3,i*3+1,i*3+2]];
    {vertices:vertices,faces:faces,edges:edges,
        corners:corners,triangles:triangles,flat:true,uvs:null,
        normals:if (len(normals)^ == 0) null else triplets(normals)^,material_indices:material_indices}
}

pub fn native_polygons(mesh, loop_slide) array^ {
    var offset = 0
    var i = 0
    var offsets = {}
    while (i < len(mesh.faces)^) {
        offsets[string(i)] = offset
        offset = offset+len(mesh.faces[i])^
        i = i+1
    }
    return [[for (p in mesh.vertices) for (c in p) c], [for (face in mesh.faces) for (index in face) index],
        [*[for (j in 0 to i-1) offsets[string(j)]],offset],
        if (mesh.material_indices == null or loop_slide) [] else mesh.material_indices,loop_slide,
        *[for (layer in uv_layers.layers(mesh)) [for (uv in layer.coords) for (c in uv) c]]]
}
