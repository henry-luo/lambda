// D9.3.4: the host resolves live frames after each ancestor's spring rotation.
import spring: .spring
import source: .spring_document
import t: lambda.scene.transform

fn chain_at(profile, index) map^ {
    if (not (profile is map and profile.springs is array and index is int and
        index >= 0 and index < len(profile.springs)^)) raise error("vrm spring: invalid spring index")
    else profile.springs[index]
}
fn walk(profile, index, states, frame_at, delta, initializing, segment, completed, rotations) map^ {
    let chain = profile.springs[index]
    let joints = chain.joints;
    if (segment >= len(joints)^ - 1) {states:completed,rotations:rotations}
    else {
        // The callback must derive this frame from all preceding rotations, including skipped nodes.
        let node = joints[segment].node, child = joints[segment + 1].node
        let live = frame_at(segment,node,child,rotations)^
        let checked = if (not (live is map and live.frame is map)) raise error("vrm spring: invalid live frame")
        let colliders = if (initializing) [] else source.world_colliders(profile,index,live.matrices)^ 
        let options = {*:joints[segment].settings,colliders:colliders}
        let next = if (initializing)
            (if (chain.center == null) spring.initialize(live.frame,live.child,live.restRotation)^
                else spring.initialize_center(live.frame,live.child,live.restRotation,live.center)^)
            else (if (chain.center == null) spring.step(states[segment],live.frame,options,delta)^
                else spring.step_center(states[segment],live.frame,options,delta,live.center)^);
        walk(profile,index,states,frame_at,delta,initializing,segment+1,[*completed,next],
            [*rotations,{node:node,rotation:next.rotation}])^
    }
}
// Initialization captures rest frames; the final source joint supplies a tail only.
pub fn initialize(profile: map, index: int, frame_at) map^ {
    let chain = chain_at(profile,index)^
    let checked = if (not (frame_at is fn)) raise error("vrm spring: expected a frame callback");
    walk(profile,index,[],frame_at,0,true,0,[],[])^
}
pub fn step(profile: map, index: int, states: array, frame_at, delta) map^ {
    let chain = chain_at(profile,index)^
    let checked = if (not (frame_at is fn) or len(states) != len(chain.joints)^ - 1)
        raise error("vrm spring: invalid chain state or frame callback")
    let checked_delta = if (not t.numeric(delta) or delta < 0) raise error("vrm spring: invalid time step");
    walk(profile,index,states,frame_at,delta,false,0,[],[])^
}
