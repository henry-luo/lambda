// Engine loop follows the car's revs through the native Scene3D audio transport.
// The document owns the source and retires it with the scene (D5.5.2 / D11.3.1).
import dom
import resources: ~~.mod_resources
import runtime: lambda.scene3d.runtime
import u: .mod_util

pub fn initial() => {active: false, muted: false, session: null, identity: null, pitch: 0.0, gain: 0.0}
pub fn pitch(rpm) => 0.82 + u.clamp((rpm - 800.0) / 6200.0, 0.0, 1.0) * 0.65
pub fn gain(throttle, speed) => 0.17 + 0.28 * u.clamp(throttle, 0.0, 1.0) + 0.08 * u.clamp(speed / 45.0, 0.0, 1.0)

pub pn start(scene, sound) {
    if (sound.active or sound.muted) { return sound }
    let root = dom.root_node(scene)
    var source = dom.get_element_by_id(root, "engine-source")
    if (source == null) {
        source = dom.create_element(dom.owner_document(scene), "audio-source")
        for (k, value in {id: "engine-source", clip: "engine-loop", spatial: "none", loop: "true", gain: "0.17", pitch: "0.82", smoothing: "0.12"})
            dom.set_attribute(source, k, value)
        dom.append_child(scene, source)
    }
    dom.set_attribute(source, "pitch", "0.82")
    dom.set_attribute(source, "gain", "0.17")
    let snapshot = runtime.audio_snapshot(scene) ^ { null }
    if (snapshot == null or (len(snapshot.sources) ^ { 0 }) == 0) { return sound }
    let existing = [for (c in snapshot.clips where c.id == "engine-loop") c]
    let bytes = if (len(existing) == 0) input(url_resolve(resources.entry_uri()^, "assets/audio/creative_engine.wav")^, 'binary') ^ { null } else null
    let loaded = if (len(existing) > 0) snapshot else if (bytes == null) null
        else runtime.audio_clip(scene, {session: snapshot.session, id: "engine-loop", expected: 0, bytes: bytes}) ^ { null }
    if (loaded == null) { return sound }
    let speaker = [for (s in loaded.sources where s.id == "engine-source") s][0]
    let played = runtime.audio_command(scene, {session: loaded.session, source: speaker.id, identity: speaker.identity, action: "play"}) ^ { null }
    if (played == null) { return sound }
    return {*: sound, active: true, session: loaded.session, identity: speaker.identity, pitch: 0.82, gain: 0.17}
}
pub pn stop(scene, sound) {
    if (sound.active) runtime.audio_command(scene, {session: sound.session, source: "engine-source", identity: sound.identity, action: "stop"}) ^ { null }
    return {*: sound, active: false}
}
pub pn tick(scene, sound, car, throttle) {
    if (not sound.active) { return sound }
    let p = round(pitch(car.rpm) * 20.0) / 20.0
    let g = round(gain(throttle, sqrt(car.vx * car.vx + car.vz * car.vz)) * 20.0) / 20.0
    if (p != sound.pitch or g != sound.gain) {
        let source = dom.get_element_by_id(dom.root_node(scene), "engine-source")
        if (p != sound.pitch) dom.set_attribute(source, "pitch", string(p)^)
        if (g != sound.gain) dom.set_attribute(source, "gain", string(g)^)
    }
    return {*: sound, pitch: p, gain: g}
}
