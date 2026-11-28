// Estuary Bridge: the asphalt must sit above the deck slab throughout the span.
import roads: ~~.~~.demo.midtown.mod_roads
import mesh: ~~.~~.demo.midtown.mod_land_mesh

let bridge = [for (st in roads.STRUCTURES where st.kind == "cable") st][0]
let deck = mesh.cable_bridge(bridge)^.deck
// The first cuboid is the main slab; curbs and abutments follow in the merged buffer.
let top = max([for (i in 0 to 23) deck.positions[3 * i + 1]])
let samples = roads.LOOP.samples^
let road = [for (p in samples where p.s >= bridge.a and p.s <= bridge.b) p.y];
{deck_below_road: min(road) - top >= 0.05,
 clearance_cm: round((min(road) - top) * 100.0),
 bridge_level: max(road) - min(road) < 0.001}
