// Ground-floor uses should follow the building type and leave retail a minority of office parcels.
import city: ~~.~~.demo.midtown.mod_city
import mesh: ~~.~~.demo.midtown.mod_mesh
import scene: ~~.~~.demo.midtown.mod_scene

let buildings = city.BUILDINGS
let homes = [for (b in buildings where b.kind == "R") b]
let offices = [for (b in buildings where b.kind == "O") b]
let towers = [for (b in buildings where b.kind == "T" and b.base) b]
let shops = [for (b in offices where b.ground_style in ["shop-a", "shop-b"]) b]
let banded = [for (b in buildings where b.base) b]
let unbanded = [for (b in buildings where not b.base) b]
let day = scene.look_edits("day", false)
let night = scene.look_edits("night", false);
{homes_are_residential: all([for (b in homes) b.ground_style == (if (b.style == 2) "home-brick" else "home-light")]),
 towers_have_lobbies: all([for (b in towers) b.ground_style in ["lobby-glass", "lobby-stone"]]),
 shops_are_a_minority: len(shops) > 0 and len(shops) * 2 < len(offices),
 both_shop_styles: all([for (style in ["shop-a", "shop-b"]) len([for (b in shops where b.ground_style == style) b]) > 0]),
 offices_have_lobbies: any([for (b in offices) b.ground_style in ["lobby-glass", "lobby-stone"]]),
 every_style_is_used: all([for (style in city.GROUND_STYLES) len([for (b in buildings where b.ground_style == style) b]) > 0]),
 only_bases_have_bands: all([for (b in banded) b.ground_style != "none"]) and all([for (b in unbanded) b.ground_style == "none"]),
 bands_have_geometry: all([for (style in city.GROUND_STYLES, let b = [for (x in banded where x.ground_style == style) x][0])
    len(mesh.ground_floor(b, city.CURB)^.positions) > 0]),
 lights_follow_look: all([for (style in city.GROUND_STYLES,
    let a = [for (e in day where e.id == "m-ground-" ++ style) e][0],
    let b = [for (e in night where e.id == "m-ground-" ++ style) e][0]) b.value > a.value])}
