// S12.1.1v3/D9.5.6: live document mutation crosses the Radiant host boundary.
import radiant

pub pn play(node) { return radiant.physics(node, {operation: "play"}) }
pub pn pause(node) { return radiant.physics(node, {operation: "pause"}) }
pub pn reset(node) { return radiant.physics(node, {operation: "reset"}) }
pub pn step(node, ticks = 1) { return radiant.physics(node, {operation: "step", ticks: ticks}) }
pub pn snapshot(node) { return radiant.physics(node, {operation: "read"}) }
pub pn events(node) { return radiant.physics(node, {operation: "events"}) }
pub pn command(node, commands, snapshot = true) {
    return radiant.physics(node, {operation: "apply", commands: commands, snapshot: snapshot})
}
pub pn query(node, queries) { return radiant.physics(node, {operation: "query", queries: queries}) }
// the existing coordinator applies this collision-resolved target on the next physics tick.
pub pn move(node, body, displacement, options = {}) {
    return radiant.physics(node, {*: options, operation: "move", body: body, displacement: displacement})
}
