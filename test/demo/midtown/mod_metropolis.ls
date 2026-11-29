// Metropolis uses the reference's mesh-derived ground and wall probes.
import s: lambda.scene3d
import camera: lambda.scene3d.camera
import resources: ~~.mod_resources

pub let GROUND_NORMAL = 0.72
pub let MAX_STEP = 0.45
pub let WALL_NORMAL = 0.35
let WALL_BOUNDS_EPSILON = 0.000001 // keep rounding at a triangle edge from hiding a possible hit
let SUPPORT_OFFSETS = [[0.0, 0.0], [0.9, 0.0], [-0.9, 0.0], [0.0, 0.9], [0.0, -0.9]]
// The reference probes 0.9 m above its 0.62 m ride height; Midtown stores ground height.
pub let WALL_HEIGHT = 0.62 + 0.9

pub fn load_terrain() any^ => input(url_resolve(resources.entry_uri()^, "assets/city/metropolis-terrain.json")^, 'json')^
pub fn model(terrain) element^ => s.load(url_resolve(resources.entry_uri()^, "assets/city/metropolis-drive.glb")^,
    {id: "metropolis", lights: false, 'cast-shadow': false, transform: {position: terrain.offset}})^

fn cell(data, x, z) any^ => (let key = string(int(floor(x / data.grid))^) ++ "," ++ string(int(floor(z / data.grid))^), data.cells[key] or [])
fn triangle(data, k) => (let t = data.triangles[k], [[t[0], t[1], t[2]], [t[3], t[4], t[5]], [t[6], t[7], t[8]]])
fn normal_y(data, k) => data.triangles[k][10]
// Water is visible geometry, but it cannot support a car.
fn supports_car(data, k) => data.triangles[k][12] != true
fn ground_hits(data, x, z) any^ {
    let ray = {origin: [x, 600.0, z], direction: [0.0, -1.0, 0.0]}
    let candidates = [for (k in cell(data, x, z)^ where (supports_car(data, k) and normal_y(data, k) >= GROUND_NORMAL)^) k];
    [for (k in candidates, let tri = triangle(data, k), let hit = camera.triangle_hit(ray, tri[0], tri[1], tri[2])
        where (hit != null and hit.distance <= 1200.0)^)
        hit.position[1]]
}
// Follow the highest reachable surface so an overlapping ramp wins over the ground below it.
pub fn ground(data, x, z, expected = null) any^ {
    let hits = ground_hits(data, x, z)^;
    if (len(hits) == 0) null
    else if (expected == null) max(hits)
    else (let eligible = [for (y in hits where y <= expected + MAX_STEP) y],
        if (len(eligible) == 0) null else max(eligible))
}

// Two supporting samples are sufficient; do not cast the remaining ground rays.
fn supported(data, x, z, expected, i, found) any^ => if (found >= 2) true
    else if (i >= len(SUPPORT_OFFSETS)) false
    else (let p = SUPPORT_OFFSETS[i], let y = ground(data, x + p[0], z + p[1], expected),
        supported(data, x, z, expected, i + 1, found + (if (y != null and y <= expected + MAX_STEP) 1 else 0)))
pub fn drivable(data, x, z, expected) any^ => supported(data, x, z, expected, 0, 0)

// Conservative bounds reject walls outside the finite ray before the triangle intersection.
fn spans(a, b, c, lo, hi) => max(a, max(b, c)) + WALL_BOUNDS_EPSILON >= lo and min(a, min(b, c)) - WALL_BOUNDS_EPSILON <= hi

// A short swept ray on either side of the chassis detects the same near-vertical surfaces as the source.
pub fn blocked(data, before, after, radius = 1.05, height = WALL_HEIGHT) any^ {
    let dx = after.x - before.x, dz = after.z - before.z, distance = sqrt(dx * dx + dz * dz);
    if (distance < 0.02) false else {
        let fx = dx / distance, fz = dz / distance
        let hits = [for (side in [0.0 - radius, 0.0, radius],
            let x = before.x + fz * side, let z = before.z - fx * side,
            let ray = {origin: [x, before.y + height, z], direction: [fx, 0.0, fz]},
            let ex = x + fx * (distance + radius), let ez = z + fz * (distance + radius),
            // Most sweeps stay in one grid cell; avoid concatenating that same list four times.
            let ids = if (floor(x / data.grid) == floor(ex / data.grid) and floor(z / data.grid) == floor(ez / data.grid)) cell(data, x, z)^
                else unique([*cell(data, x, z)^, *cell(data, ex, z)^, *cell(data, x, ez)^, *cell(data, ex, ez)^]),
            let candidates = [for (k in ids, let t = data.triangles[k]
                where (t[10] <= WALL_NORMAL and spans(t[0], t[3], t[6], min(x, ex), max(x, ex)) and
                    spans(t[2], t[5], t[8], min(z, ez), max(z, ez)) and spans(t[1], t[4], t[7], before.y + height, before.y + height))^) k])
            *[for (k in candidates, let tri = triangle(data, k),
                let hit = camera.triangle_hit(ray, tri[0], tri[1], tri[2]) where (hit != null and hit.distance <= distance + radius)^) hit]];
        len(hits) > 0
    }
}
