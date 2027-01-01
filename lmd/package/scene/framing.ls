// D10.1.11v2: derive a view camera from the prepared geometry of any format.
import camera: .camera
import t: .transform

let DRAWABLES = ['mesh', 'points', 'line', 'line-segments']
pub fn node_matrix(n) array^ => if (n.matrix is array) n.matrix
    else if (n.quaternion is array) t.compose(n.position or [0.0, 0.0, 0.0], n.quaternion, n.scale or [1.0, 1.0, 1.0])
    else t.matrix(n.position or [0.0, 0.0, 0.0], n.rotation or [0.0, 0.0, 0.0], n.scale or [1.0, 1.0, 1.0])

fn children(n) array => content(n) ^ { [] }
fn position_bounds(geometry) any^ {
    if (geometry.type=='box' or geometry.type=='plane') {
        let half=(geometry.size or [1,1,1])*0.5
        return {lo:half*(-1),hi:half}
    }
    let positions = geometry.positions
    let vertex_count = if (positions is array) (len(positions)^ div 3) else 0;
    if (vertex_count == 0) null else {
        let axes = [for (axis in 0 to 2) [for (i in 0 to (vertex_count - 1)) positions[3*i + axis]]];
        {lo: [for (values in axes) min(values)^], hi: [for (values in axes) max(values)^]}
    }
}

// Cache local bounds once per shared geometry. Inline drawables retain their parent transform.
fn geometry_index(n) any^ => if (name(n) == 'geometry' and n.id != null)
    [(n.id, position_bounds(n)^)]
    else [for (child in children(n)) *geometry_index(child)^]

fn walk(n, parent, defs) any^ {
    let kind = name(n);
    if (contains(['resources', 'skeleton', 'animation-clip'], kind) or n.visible == false) []
    else if (kind == 'geometry') {
        let box = position_bounds(n)^;
        if (box == null) [] else [t.bounds(parent, box.lo, box.hi)^]
    } else {
        let matrix = if (n.matrix != null or n.position != null or n.rotation != null or n.quaternion != null or n.scale != null)
            t.multiply(parent, node_matrix(n)^)^ else parent
        let box = if (contains(DRAWABLES, kind) and n.geometry != null) defs[n.geometry] else null;
        if (n.instances!=null) [for (m in n.instances,let world=t.multiply(matrix,m)^)
            *if (box!=null) [t.bounds(world,box.lo,box.hi)^] else [for (c in children(n)) *walk(c,world,defs)^]]
        else if (box != null) [t.bounds(matrix, box.lo, box.hi)^]
        else [for (child in children(n)) *walk(child, matrix, defs)^]
    }
}

pub fn bounds(asset) any^ {
    let identity = node_matrix({})^
    let boxes = walk(asset, identity, map(geometry_index(asset)^))^;
    if (len(boxes) == 0) {min: [-1.0, -1.0, -1.0], max: [1.0, 1.0, 1.0]}
    else {min: [for (a in 0 to 2) min([for (b in boxes) b.lo[a]])^],
          max: [for (a in 0 to 2) max([for (b in boxes) b.hi[a]])^]}
}

pub fn frame(asset) map^ {
    let box = bounds(asset)^
    let center = [for (axis in 0 to 2) box.min[axis] + (box.max[axis]-box.min[axis])*0.5]
    let extent = camera.subtract(box.max, box.min)
    let radius = max(0.000001, 0.5 * sqrt(camera.dot(extent, extent)))
    let position = camera.add(center, camera.times(camera.unit([0.68, 0.42, 1.0]), radius*3.5));
    {box:box,center:center,radius:radius,position:position}
}
