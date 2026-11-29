// Mesh probes must select the right deck and detect a wall across a grid boundary.
import city: ~~.~~.demo.midtown.mod_metropolis
import vehicle: ~~.~~.demo.midtown.mod_vehicle
import assets: lambda.scene3d.asset
import scene: lambda.scene3d

let data = {grid: 4.0,
    triangles: [[0.0, 0.0, 0.0, 0.0, 0.0, 10.0, 10.0, 0.0, 0.0, 0.0, 1.0, 0.0, false],
        [0.0, 5.0, 0.0, 0.0, 5.0, 10.0, 10.0, 5.0, 0.0, 0.0, 1.0, 0.0, false],
        [4.3, 0.0, 0.0, 4.3, 3.0, 0.0, 4.3, 0.0, 10.0, 1.0, 0.0, 0.0, false]],
    cells: map([("0,0", [0, 1]), ("1,0", [0, 1, 2])])}
// The ramp is slightly above the grass, but closer to it than the next deck.
let overlap = {grid: 4.0, triangles: [data.triangles[0],
    [0.0, 0.2, 0.0, 0.0, 0.2, 10.0, 10.0, 0.2, 0.0, 0.0, 1.0, 0.0, false],
    data.triangles[1], [0.0, 8.0, 0.0, 0.0, 8.0, 10.0, 10.0, 8.0, 0.0, 0.0, 1.0, 0.0, true]],
    cells: map([("0,0", [0, 1, 2, 3])])}
let sea = {grid: 4.0, triangles: [overlap.triangles[3]], cells: map([("0,0", [0])])}
let high_only = {grid: 4.0, triangles: [data.triangles[1]], cells: map([("0,0", [0])])}
let open_road = {grid: 10000.0,
    triangles: [[0.0, 0.0, 0.0, 0.0, 0.0, 3000.0, 3000.0, 0.0, 0.0, 0.0, 1.0, 0.0, false]], cells: map([("0,0", [0])])}
// A narrow strip supports the centre and right probe, but not the other three.
let strip = {grid: 4.0, triangles: [
    [0.8, 0.0, 0.8, 2.1, 0.0, 0.8, 2.1, 0.0, 1.2, 0.0, 1.0, 0.0, false],
    [0.8, 0.0, 0.8, 2.1, 0.0, 1.2, 0.8, 0.0, 1.2, 0.0, 1.0, 0.0, false]], cells: map([("0,0", [0, 1])])}
let actual = input("test/demo/midtown/assets/city/metropolis-terrain.json", 'json')^
let start = actual.spawn
let car = {*: vehicle.spawn(start.x, start.z, start.heading), y: start.y}
let gas = {*: vehicle.IDLE, throttle: 1.0}
let after = vehicle.step(car, gas, 1.0 / 60.0, [], actual)
let original_mesh = <mesh id: "wall">
let default_mesh = assets.rewrite(original_mesh, "default", {})
let no_shadow_mesh = assets.rewrite(original_mesh, "city", {'cast-shadow': false})
fn bad_shadow_count(node) any^ => (if (name(node) == 'mesh' and node["cast-shadow"] != false) 1 else 0) +
    sum([for (child in (content(node) ^ { [] })) bad_shadow_count(child)^])
let imported = scene.load("test/demo/midtown/assets/city/metropolis-drive.glb", {id: "city", 'cast-shadow': false})^;
// This path enters the coastal ramp where the original probe followed grass underneath it.
let ramp_start = {*: vehicle.spawn(-750.0, 160.0, math.atan2(-1.0, -0.4)), y: city.ground(actual, -750.0, 160.0)^}
let ramp_end = reduce([ramp_start, *[for (i in 1 to 180) i]], (c, i) any^ => vehicle.step(c, gas, 1.0 / 60.0, [], actual))^
let ramp_deck = city.ground(actual, ramp_end.x, ramp_end.z)^;
// An unobstructed road lets the car accelerate above its former 176 km/h ceiling and stop again.
let open_start = {*: vehicle.spawn(100.0, 100.0, 0.0), y: 0.0}
let open_fast = reduce([open_start, *[for (i in 1 to 1200) i]], (c, i) any^ => vehicle.step(c, gas, 1.0 / 60.0, [], open_road))^
let open_stopped = reduce([open_fast, *[for (i in 1 to 360) i]], (c, i) any^ =>
    if (vehicle.forward_speed(c) <= 0.2) c else vehicle.step(c, {*: vehicle.IDLE, brake: 1.0}, 1.0 / 60.0, [], open_road))^;
{highest: city.ground(data, 2.0, 2.0), lower_deck: city.ground(data, 2.0, 2.0, 0.0),
 upper_deck: city.ground(data, 2.0, 2.0, 5.0), missing: city.ground(data, 20.0, 20.0),
 reachable_ramp: abs(city.ground(overlap, 2.0, 2.0, 0.0)^ - 0.2) < 0.001,
 separate_overpass: city.ground(overlap, 2.0, 2.0, 5.0),
 inaccessible_deck: city.ground(high_only, 2.0, 2.0, 0.0) == null, water_not_ground: city.ground(sea, 2.0, 2.0) == null,
 two_supports: city.drivable(strip, 1.0, 1.0, 0.0), one_support: not city.drivable(strip, 1.5, 1.0, 0.0),
 wall: city.blocked(data, {x: 3.8, y: 0.0, z: 1.0}, {x: 4.4, z: 1.0}, 0.0),
 above_wall: city.blocked(data, {x: 3.8, y: 5.0, z: 1.0}, {x: 4.4, z: 1.0}, 0.0),
 clear: city.blocked(data, {x: 1.0, y: 0.0, z: 1.0}, {x: 1.5, z: 1.0}, 0.0),
 source_triangles: len(actual.triangles), spawn_supported: abs(city.ground(actual, start.x, start.z, start.y)^ - start.y) < 0.001,
 source_wall: city.blocked(actual, {x: -1.995726, y: 9.864233, z: -5.279334}, {x: -3.02514, z: -6.994066}, 0.0),
 accelerates: vehicle.speed(after) > 0.0, stays_on_ground: abs(after.y - start.y) < 0.01,
 ramp_climbs: ramp_end.x < -780.0 and ramp_end.y > ramp_start.y + 2.0,
 ramp_follows_deck: abs(ramp_end.y - ramp_deck) < 0.15,
 faster_on_open_road: vehicle.speed(open_fast) * 3.6 > 200.0 and vehicle.speed(open_fast) * 3.6 < 221.0,
 brakes_from_top_speed: vehicle.speed(open_stopped) < 0.3 and open_stopped.damage == 0.0,
 sea_is_not_road: city.ground(actual, 50.0, -750.0) == null,
 under_bridge_is_not_road: not city.drivable(actual, 50.0, -950.0, 7.123)^,
 shadow_default_preserved: default_mesh["cast-shadow"] == null, shadow_override: no_shadow_mesh["cast-shadow"] == false,
 imported_shadow_exceptions: bad_shadow_count(imported)}
