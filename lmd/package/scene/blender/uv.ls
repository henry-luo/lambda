// Corner UV layers share the two streams supported by Scene3D and GLB.
pub let LIMIT = 2
pub let DEFAULT_NAME = "UVMap"

let UNIT_SQUARE = [[0,0],[1,0],[1,1],[0,1]]

// Blender initializes triangles and quads from a square and longer faces
// from a regular polygon in corner order.
pub fn initialize(mesh) array^ =>
    [for (face in mesh.faces, let count = len(face)^)
        for (i,vertex in face, let angle = 2*math.pi*i/count)
            if (count <= 4) UNIT_SQUARE[i] else [0.5+0.5*sin(angle),0.5+0.5*cos(angle)]]

pub fn layers(mesh) array =>
    if (mesh.uv_names == null) (if (mesh.uvs == null) [] else [{name:DEFAULT_NAME,coords:mesh.uvs}])
    else [for (i,key in mesh.uv_names) {name:key,coords:if (i == 0) mesh.uvs else mesh.uvs1}]

pub fn names(mesh) array => [for (layer in layers(mesh)) layer.name]
pub fn active(mesh) int => if (mesh.uv_active == null) 0 else mesh.uv_active
pub fn render(mesh) int => if (mesh.uv_render == null) 0 else mesh.uv_render

pub fn index(mesh, name) => [for (i,layer in layers(mesh) where layer.name == name) i][0]

pub fn store(mesh, layers, active, render) map =>
    {*:mesh,uv_names:[for (layer in layers) layer.name],uvs:layers[0].coords,uvs1:layers[1].coords,
        uv_active:active,uv_render:render}

pub fn remap(mesh, source, order) map^ {
    let attributes = layers(source);
    if (len(attributes) == 0) mesh
    else store(mesh,[for (layer in attributes) {name:layer.name,coords:[for (i in order) layer.coords[i]]}],
        active(source),render(source))
}

pub fn aligned(mesh, names) array =>
    [for (key in names, let at = index(mesh,key)) if (at == null) null else layers(mesh)[at].coords]

pub fn describe(mesh) map^ {
    let attributes = layers(mesh);
    {layers:attributes,active:attributes[active(mesh)].name,render:attributes[render(mesh)].name}
}
