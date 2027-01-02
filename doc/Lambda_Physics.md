# Lambda Physics

The initial physics implementation provides a native C 3D rigid-body engine,
physics-bearing `scene3d` elements, pure batch simulation, and the
`lambda.physics` package. It follows **S12.1.1v3**: constructors and batch
computation are pure; live scene controls are procedures. Package paths follow
**D9.3.4**, with native entry points under `lambda.sys.*` (**S17.2.1**).

## Static USD physics

Under D9.3.4 and D10.1.11v2, [`lambda.physics.usd`](../lmd/package/physics/usd.ls)
maps the composed scene to the same descriptions used by the native engine.
Opening a USD document never starts simulation.

```lambda
import usd: lambda.scene.usd
import stage: lambda.scene.stage
import physics: lambda.physics

let room=usd.read_stage("test/scene3d/assets/usd/shot.usda")^
let scene=stage.project(room,{physics:true})^.scene;
physics.simulate(scene,{steps:4,sample_every:4})^.ticks
```

The adapter converts lengths to metres, densities to kg/m³ and angular
velocities to radians per second. It resolves joint endpoints after placing
references. Fixed and kinematic mesh colliders use zero density. The engine
derives mass properties from the colliders. A positive mass on a body with
one box, sphere or capsule fixes the density of that shape.

A hinge or slider can have a force or acceleration drive. A spherical joint
with equal positive cone angles becomes a cone-twist constraint. The adapter
also reads break forces, break torques and connected-body collision flags.
A six-axis joint can become a fixed joint, ball joint, hinge or slider when
its locked axes and limits describe exactly that constraint. See the
[Z-up slider](../test/scene3d/assets/usd/slider.usda) and the
[simulation checks](../test/lambda/physics/usd_constraints.ls).

Explicit collision pairs and collider collections with includes, excludes and
group filtering compile into at most 32 distinct collision classes. Keep the
[source stage](Lambda_Packages.md#static-usd-interchange) to save the original
collections and joint schemas. A fresh export supports specialized and
six-axis joints and rejects raw collision masks. Custom inertia tensors and
unequal friction coefficients remain outside this profile.

### Six-axis joints and articulated bodies

Under D9.3.4 attach a `'six-dof'` joint to two named bodies. The first
attachment frame defines `x`, `y` and `z` in metres. `rx`, `ry` and
`rz` are components of the principal relative rotation vector in radians.
Each coordinate can have two stops, one stop, a motor, or any combination.
Equal stops lock that coordinate. Omitted bounds leave it free.

```lambda
let lock={'lower-limit':0,'upper-limit':0}
let wrist=<joint id:"wrist",type:'six-dof','body-a':"arm",'body-b':"hand",
    articulated:true,
    axes:{x:lock,y:lock,z:{'lower-limit':0,'upper-limit':0.05},
        rx:{motor:true,'motor-target':0.2,stiffness:40,damping:8,'motor-max-force':3},
        ry:{'lower-limit':-0.3,'upper-limit':0.3},rz:lock}>
```

The solver couples linear and angular motion through both lever arms and
the inertia of both bodies. A sampled joint reports `translation` and
`rotation_vector` with three components each. A rotation vector changes
branch at half a turn. Use a hinge for a dedicated twist coordinate.

Set `articulation:true` on a scene for a connected rig or `articulated:true`
on individual joints. A joint can opt out with `'exclude-from-articulation':true`.
The USD adapter follows body relationships from an articulation root on a
group, body or joint. It never crosses an absent world endpoint. A fixed base
uses an anchor. A floating rig has no fixed anchor. The native solver couples
bilateral rows across links, including branches. Contacts, stops and bounded
drives iterate with this solve. This is a maximal-coordinate formulation.
See the [round-trip and simulation checks](../test/lambda/physics/usd_articulation.ls).

### Reduced-coordinate dynamics

**D9.3.4 / S12.1.1v3 / D10.1.11v2**. Select `<physics solver:'reduced'>`
for a tree. The same setting works in `p.simulate(scene,{solver:'reduced'})^`
and `stage.project(stageValue,{physics:true,solver:'reduced'})^`. The default
remains `'maximal'`. The reduced setting applies to the whole world. Each active
tree joint connects a parent `body-a` to one dynamic child `body-b`.
A root without a parent floats when dynamic. Use a fixed body to anchor a
mechanism. A ground collider does not anchor the character.

```lambda
import p: lambda.physics
let rig = <scene <physics solver:'reduced'>
    p.body("base",[],{type:'fixed'});
    p.body("arm",[p.collider("shape",'box',{size:[0.2,1,0.2]})],
        {position:[0,-0.5,0]});
    p.joint("shoulder",'spherical',"base","arm",{'anchor-b':[0,0.5,0]})>
let requested = p.dynamics(rig,{desired:[1,0,0]})^
let check = p.dynamics(rig,{effort:requested.inverse})^
let trace = p.simulate(rig,{steps:60,effort:requested.inverse,
    commands:[{tick:10,effort:[0,0,0]}]})^
```

`p.dynamics` evaluates the supplied pose and velocities without advancing time.
It selects reduced coordinates and returns the following fields.

| Field | Meaning |
|---|---|
| `coordinates` | Ordered records with `body`, `joint` and `axis`. A floating root has a null joint. |
| `position`, `velocity` | Current generalized configuration and rates. |
| `acceleration` | ABA forward dynamics for `effort` or zero applied effort. |
| `inverse` | RNEA effort needed for `desired` acceleration, default zero. |
| `bias` | RNEA at zero acceleration including gravity, damping, velocity terms and specified loads. |
| `mass_matrix` | Symmetric CRBA joint inertia. For acceleration a, inverse effort equals M a + bias. |

Roots follow body declaration order. Children follow breadth-first joint order.
Within a link, axes follow x, y, z, rx, ry, rz with locked directions omitted.
A hinge contributes one axis, a ball three, a fixed joint zero and a six-axis
joint up to six. The total is dynamic. Tests cover [every size from 3 to 18](../test/lambda/physics/reduced.ls)
and an [18-coordinate biped](../test/lambda/physics/floating_biped.ls) with
six floating and twelve joint coordinates. The dense analysis API is capped
at 1024 coordinates. Stepping uses per-link blocks.

Local joint translations use metres. Local rotations use radians in the
parent attachment frame and a principal rotation vector for multiaxis joints.
Floating roots report centre position and a rotation vector, with world
linear and angular velocity. Their last three speeds are angular velocities,
not componentwise derivatives of the rotation vector. Use the returned
layout and leave all six base efforts at zero for an unactuated character.
Joint efforts are generalized forces in newtons or torques in newton-metres.

Pass `external:[{type:'force',body:"arm",value:[0,0,1]}]` to `p.dynamics`
for an external load. Simulation accepts the ordinary scheduled body commands.
An `effort` array persists until replaced by a scheduled `effort` at a tick.
Analytic queries describe free motion before contact impulses, stops, distance
constraints and motor drives. Simulation enforces those constraints. The
contact solver applies impulses through the tree and reconstructs link poses
from the integrated coordinates.

Use maximal mode for cyclic rigs, multiple parents, breakable tree joints
or continuous collision detection. A distance joint is an additional
constraint. Reduced mode uses discrete contacts and keeps its links awake.
The biped example checks ground support and a timed knee torque. Gait
planning, feedback balance and action selection remain controller responsibilities.

## Scene descriptions

A physics-bearing `<scene>` contains one `<physics>` configuration and
`<'rigid-body'>` nodes. Each body contains explicit `<collider>` descriptions
and may contain ordinary meshes. The quoted tag spelling is required for the
hyphenated Lambda element name.

```lambda
import physics: lambda.physics

let scene = <scene
    <physics gravity: [0.0, -9.81, 0.0], timestep: 0.01>
    <'rigid-body' id: "ball", type: 'dynamic', position: [0.0, 3.0, 0.0],
        <collider id: "ball-shape", shape: 'sphere', radius: 0.5>
    >
>;
let trace = physics.simulate(scene, {steps: 100, sample_every: 10})^;
physics.chart_data(trace, {body: "ball"})
```

Collider shapes are `'sphere'`, `'box'`, `'capsule'`, `'convex'`, `'mesh'` and `'heightfield'`. Box `size` gives full
extents. Spheres use `radius` (default 0.5). Capsules extend along local Y:
`radius` defaults to 0.5 and `height` defaults to 1, measuring the cylindrical
part between the hemispheres. Total end-to-end length is `height + 2 * radius`.
Radius must be positive and height nonnegative; height zero gives a sphere.
Body and collider rotations orient the capsule axis.

Convex colliders supply `vertices` as 4–64 local points. Lambda accepts nested
triples or a flat numeric array; HTML attributes accept flat numeric text.
The engine cooks the convex hull, merges coplanar faces and copies its geometry
into the world. Duplicate and interior points are allowed. Coplanar/collinear
clouds, nonfinite coordinates and geometry too thin for the cooking tolerance
report errors. The tolerance is relative to the cloud's largest extent
(approximately 1e-9). A world admits at most 65536 source vertices/height samples
across all its colliders, charged before welding.
Volume, centre of mass and the full inertia tensor come from the cooked solid,
including products of inertia and compound offsets. Bodies may be dynamic,
fixed or kinematic. Colliders may also reference same-scene geometry as described below.

```lambda
<collider id: "tetra-shape", shape: 'convex', density: 6.0,
    vertices: [[0,0,0], [1,0,0], [0,1,0], [0,0,1]]>
```

Environment colliders use indexed triangle surfaces, including concave/open
meshes; they must belong to fixed or kinematic bodies and have density zero.
`mesh` requires `vertices` and zero-based CCW `indices`, as nested triples,
flat arrays or flat numeric text. Cooking copies the buffers, welds exact
positions and builds a BVH with edge/vertex adjacency. Invalid indices,
degenerate/duplicate triangles, inconsistent winding and nonmanifold edges
report errors. Open boundaries are allowed.

`heightfield` requires integer `rows`/`columns` (at least two), exactly
`rows * columns` row-major `heights`, and optional `'cell-size':[width,depth]`
(default `[1,1]`, both positive). Heights accept flat arrays, nested rows or
numeric text. Local coordinates are `[column * width, height, row * depth]`,
starting at X/Z zero. Each cell has triangles `(a,a+columns,a+1)` and
`(a+1,a+columns,a+columns+1)`, where `a` is its upper-left sample index.
Interpolation follows these triangles, with upward CCW winding.

```lambda
<collider id: "terrain", shape: 'heightfield', rows: 2, columns: 2,
    heights: [[0.0,0.0], [0.0,2.0]], 'cell-size': [2.0,2.0]>
```

Surfaces default to front-facing collisions/rays; `'double-sided':true` admits
both sides and orients ray normals toward the ray origin. One-sided contacts
admit a convex body's centre on the front side (the hull mass centre for
convex colliders). Discrete contacts support spheres, capsules, boxes and
convex hulls. Coplanar internal-edge/vertex filtering and four-point plane
patches prevent flat tessellation seams from acting as ridges. Sharp creases
retain triangle features; smoothing arbitrary crease fans is outside this
profile. Surfaces have no enclosed solid volume or mass.

A mesh admits at most 131072 triangles; a world at most 262144. A welded
vertex admits at most 128 incident triangles. Queries and contact pairs
admit 8192 triangle tests each; manifolds admit 32 plane patches of four
points. Exhaustion reports an error, never a successful miss. Mesh tolerances
include local extent and coordinate precision. Very thin/large geometry can
still exceed numerical tolerances and report errors.

### Referenced collision geometry

A collider's `geometry` names a resource in the same scene. Forward references
are supported, and IDs use the existing scene-wide namespace. Convex and mesh
colliders can reference `<geometry type:'buffer'>`: `positions` supply local
points; mesh `indices` supply zero-based CCW triangles. An absent or empty index
stream uses consecutive triples. Convex hulls use the points independently of
render indices. Primitive, skinned and morphed render resources are outside this
static collision profile.

Physics-only definitions live inside `<resources>`. `physics.geometry(id,shape,
options)` produces `<'collision-geometry' version:1,...>` for convex, mesh or
heightfield data, using the same `vertices`, `indices`, `rows`, `columns`,
`heights` and `'cell-size'` fields as inline colliders. The collider must declare
the matching shape. These definitions create no graphics buffers. Resource
envelopes are checked during scene compilation; numeric geometry is ingested
for referenced instances.

```lambda
import physics: lambda.physics
let scene=<scene <physics>
    <'rigid-body' id:"ground",type:'fixed',
        physics.collider("ground-shape",'mesh',{geometry:"floor-data"})>
    <resources physics.geometry("floor-data",'mesh',{
        vertices:[[0,0,0],[2,0,0],[0,0,2]],indices:[[0,2,1]]})>>;
physics.validate(scene)^
```

References and inline geometry fields are mutually exclusive. Missing IDs,
wrong resource kinds/shapes, duplicate IDs and unsupported versions report
errors. Physics definitions cannot alias another resource or carry transforms.
Collider-local position/rotation, density, friction and sidedness stay on the
collider; transforms from a visual mesh are not inferred or baked into its
referenced coordinates. Data is copied into each collider's owned storage and
charged against the existing per-world quotas; shared authoring does not raise
those limits or imply shared native cooking.

Pure batch compilation and live DOM use the same lower-layer compiler
(**S12.1.1v3 / D9.1.1–D9.1.3**). Compatible live resource edits update every
referencing collider while preserving ticks, poses and velocities. Unchanged
data does not wake sleeping bodies; rejected edits retain the last working
world (**S12.1.5v2 / D5.5.3**). Assets are resolved by scene ID, without file or
network acquisition.

Density defaults to 1 for solid primitives/convex colliders and to 0 for
sensors and environment surfaces. Friction defaults to 0.5 and restitution to 0. Dynamic bodies require positive finite mass; mass, centre of
mass and inertia are computed from their colliders. Multiple colliders form
one compound body.

Coordinates use metres, kilograms and seconds by default, with Y up and
right-handed rotations in radians. Quaternion components are `[x,y,z,w]`.
Body transforms and their ancestors must have unit scale and no shear.
Render-only descendants can be scaled independently.

Body types are `'fixed'`, `'dynamic'`, `'kinematic-position'` and
`'kinematic-velocity'`. Kinematic position targets are supplied by commands;
keyframe tracks on physics-owned transforms currently report an error.

### Continuous collision detection

Set `ccd:true` on a dynamic body with exactly one solid sphere collider to
prevent fast projectiles crossing thin obstacles. This first CCD profile admits
other single-sphere dynamic bodies and fixed or translating kinematic
sphere/box/capsule/hull/mesh/heightfield environments. Sphere spin is supported:
its centre follows the centre-of-mass trajectory even with a collider offset.
Compound, capsule and hull bodies cannot enable CCD yet. A swept candidate
with a dynamic nonsphere target or rotating nonsphere environment reports an
unsupported-pair error; rotation is included in candidate bounds so it cannot
silently bypass that check. Collision groups apply. Sensors retain discrete
sampling and do not receive continuous crossing events.

The solver applies forces, gravity and damping once per tick, casts using
relative motion, advances every body to the earliest impact, solves the impact
and integrates the remaining time. A tick admits 32 impacts, 65536 candidate
pair casts and 8192 triangle tests; individual casts admit 128 iterations.
Numerical failure or exhaustion faults the step. Reads then retain the last
completed body snapshot; the failed tick publishes no events. Contact events
report pairs encountered during a completed tick, including swept impacts;
a transient pair ends on the next tick without that pair. The runtime exposes
`ccd:true`, `ccd_sphere:true` and `ccd_convex:false` to identify this coverage.
Enabling/disabling CCD is a compatible live body edit that preserves the clock
and motion (**S12.1.5v2 / D5.5.3**).

### Joints

Direct `<joint>` children of `scene3d` connect named bodies. The pure constructor
is `physics.joint(id, kind, body_a, body_b, options={})`. Forward references work
for ordinary and metadata bodies through the shared compiler
(**S12.1.1v3 / D9.1.1–D9.1.3**).

```lambda
import physics: lambda.physics
let scene=<scene
    physics.world({timestep:0.01})
    physics.joint("rod",'distance',"anchor","weight",{length:2.0})
    physics.body("anchor",[],{type:'fixed'})
    physics.body("weight",[physics.collider("shape",'sphere')],{position:[0.0,-2.0,0.0]})
>;
physics.simulate(scene,{steps:100,sample_every:100})^
```

| Kind | Constrained motion |
|---|---|
| `distance` | Fixed anchor separation; with `limits:true`, a free interval instead. |
| `spring` | Distance spring with positive `stiffness` in N/m and nonnegative `damping` in N·s/m; integrated implicitly. |
| `spherical` | Coincident anchors; all relative rotation is free. |
| `fixed` | Coincident anchors and matching attachment-frame orientation. |
| `hinge` | Coincident anchors and aligned local X axes; twist about X is free. |
| `prismatic` | Relative translation along frame A's X axis; other translation and relative rotation are locked. |
| `cone-twist` | Coincident anchors, swing inside the required `cone-angle`, and free/limited twist. |

`body-a`/`body-b` name distinct bodies, with at least one dynamic body. Joint
IDs share the scene ID namespace. `anchor-a`/`anchor-b` are local positions
relative to body origins, including compound-body centre-of-mass offsets.
`rotation-a`/`rotation-b` use Euler radians; `quaternion-a`/`quaternion-b` use
`[x,y,z,w]` and are exclusive with the corresponding Euler fields. Defaults are
zero anchors and identity orientations. Frames do not inherit a joint-node
object transform. A distance/spring's omitted `length` is inferred from the
authored attachment positions, including forward references. Explicit lengths
and distance lower limits must be positive; coincident distance anchors reject.

`limits:true` enables `lower-limit`/`upper-limit`. Distance/prismatic limits are
metres. Hinge/cone twist limits are radians within `[-pi,pi]`; twist coordinates
are periodic, not accumulated turn counters. Equal bounds lock the coordinate.
`cone-angle` must lie strictly between zero and pi. An active hinge/cone frame
at the swing/twist singularity reports an error. Inactive/broken joints can
report `coordinate:null` when their free pose has no defined twist coordinate.

`motor:true` enables `motor-speed` and `motor-max-force`. These are m/s and N
for distance/prismatic joints, rad/s and N·m for hinge/cone joints. Effort is
bounded per tick; zero effort gives no drive. Distance motors require spring
or range mode. `spring:true` on a `distance` joint is equivalent to the `spring`
kind; spring and hard range limits can coexist.

An optional `motor-target` adds an implicit spring and damper to a hinge or
slider. Positions are radians or metres. At least one gain must be positive.
The target velocity enters the damping term. For example, a hinge can aim
for 0.4 radians with up to 3 N·m of torque.

```lambda
physics.joint("servo",'hinge',"frame","arm",{
    motor:true,'motor-target':0.4,'motor-speed':0,
    stiffness:4,damping:1,'motor-max-force':3
})
```

With `'motor-acceleration':true` the solver accounts for effective mass at
the constrained anchor. The effort cap still applies. Without a target the
existing velocity motor behavior is unchanged.

`enabled` defaults to true and `collide-connected` to false. Collision disabling
applies to body pairs connected by any enabled, unbroken joint. Geometric
queries retain their existing sensor/group/source-body filtering. Contact and
joint rows share impulse/inertia operations, with a coupled bilateral solve so
offset motors and limits use inertia about the constrained attachment. Bounded
position iterations correct drift; large initial errors recover gradually.
Contacts and joints share dynamic wake/sleep islands.

`break-force` (N) and `break-torque` (N·m) default to zero, meaning unbreakable.
They test the net reaction wrench at frame B's anchor. A completed break tick
emits one `joint-break` record containing `joint`, `body_a`, `body_b`, `force`
and `torque`. Live scenes also queue `physicsjointbreak` with that detail.
Connected collision is restored on the following tick. Reading/re-rendering
an unchanged broken description retains its broken state. Enable/disable
toggles also retain a fracture; changing its constraint definition rebuilds
that joint. This lets animation/physics mode changes suspend constraints
without silently repairing them.

Frames for joint-bearing worlds add `joints` records with IDs, anchors, reaction
force/torque, coordinate, linear/angular error, `enabled` and `broken`.
`bodies` selection filters body samples; joint records remain included. The
one-million sampled-record budget includes bodies and joints. Native worlds
admit 16384 joints and eight rows per joint; scene node/ID quotas still apply.
Unsupported combinations, singular blocks and numerical/work exhaustion report
errors. Faulted reads retain the last published body and joint snapshots.

Compatible live joint edits retain the clock and native motion; unchanged joint
caches and unrelated sleeping bodies survive. Rejected edits retain the working
configuration (**S12.1.5v2 / D5.5.3**). Active joints currently reject CCD on
either attached body; a CCD candidate involving a joint-attached target also
rejects. Coupled joint/CCD TOI solving remains open alongside the wider CCD
matrix. See the admitted capsule movement and physical-bone/ragdoll profiles below.

`physics.attach(mesh_or_group, options)^` supplies the equivalent description
through a `physics` metadata map. The metadata's body ID is distinct from the
visual node ID. Collider IDs and body IDs must be unique across the scene.

### Capsule character movement

`physics.move(scene, body, displacement, options={})^` computes a copied target
against a fresh scene's sampled collision world. It does not advance or mutate
that world (**S12.1.1v3 / D9.1.1–D9.1.3**). The body must be
`kinematic-position` with exactly one solid capsule; sensors may accompany it.
The capsule's local Y axis must agree with `up` (either sign; a zero-height
capsule is a sphere). Active joint attachments reject controller movement.

```lambda
import physics: lambda.physics

let scene = <scene
    physics.world({gravity:[0.0,0.0,0.0]})
    physics.body("floor", [physics.collider("ground", 'box', {size:[20.0,1.0,20.0]})],
        {type:'fixed',position:[0.0,-0.5,0.0]})
    physics.body("hero", [physics.collider("capsule", 'capsule', {radius:0.5,height:1.0})],
        {type:'kinematic-position',position:[0.0,1.001,0.0]})
>
physics.move(scene, "hero", [2.0,0.0,0.0], {step_height:0.3,snap_distance:0.1})^
```

The controller uses shared capsule casts and contact manifolds for overlap
recovery, sweep/slide, floor and ceiling classification, ascending slope limits,
an alternative up/forward/down stair path, and downward floor snapping. It clips
against all encountered planes so sliding into a corner cannot re-enter an
earlier wall. A positive requested up displacement suppresses floor snapping.
When a downward snap meets a steep stair lip, the same bounded slide loop follows
its contact tangent and continues toward the original vertical drop limit. The
snap is committed only after finding a walkable physical support; an insufficient
drop budget retains the requested movement without adding an airborne snap
(**S12.1.5v2 / D5.5.3**).
Gravity, jump timing and input policy remain script responsibilities. Dynamic
bodies are sampled obstacles; this profile does not apply pushing impulses or
predict their future motion.

| Option | Default / meaning |
|---|---|
| `up` | `[0,1,0]`, normalized; must be finite and nonzero |
| `skin` | `0.001 × length-scale`, positive; must exceed four times the movement precision |
| `slope_angle` | π/4 radians, strictly between zero and π/2 |
| `step_height`, `snap_distance` | `0.3`, `0.1` times length scale; finite, nonnegative |
| `max_slides`, `recovery_iterations` | 8 each; 1–32 |
| `max_iterations` | 128 per cast; 1–128 |
| `geometry_budget` | 4096 shared cast/manifold calls; 1–65536 |
| `platform`, `platform_pose` | Optional previous support collider ID and copied `{position,quaternion}`; both required together |

Movement precision is `10⁻⁶ × length-scale`. Recovery uses a slightly larger
shell than casts, including exact-contact roundoff; achieved motion includes
that recovery and small separation corrections. Every movement shares an
8192-triangle work budget across mesh contact recovery and casts, and admits up
to 32 distinct collider/normal contacts. Exhausted recovery, slide, geometry,
triangle or contact budgets return an error; they never silently accept a miss.

The result contains `position`, `quaternion`, `requested`, `achieved`, `recovery`,
`grounded`, `wall`, `ceiling`, `stepped`, `ground_normal`, `ground_body`,
`platform`, `platform_pose`, `platform_velocity`, `platform_motion`, copied
`contacts` (`body`, `collider`, `point`, outward `normal`) and work counters.
`ground_body`, `platform` and `platform_pose` are null when ungrounded; ground
normal and velocity vectors are zero. A previous support pose computes its
already-achieved translation/orbit around the unchanged upright capsule; that
carry is swept against other obstacles. It does not assume how far a platform
will move in a future tick. With a matching previous support, platform velocity
is the pose-derived point displacement divided by the world's timestep;
otherwise it is the sampled rigid body's point velocity.

The same request is available in a mixed query array as
`{type:"move",body:"hero",displacement:[2,0,0],...options}`. Ordinary query
results retain their existing shapes. Live `lambda.physics.scene.move(node,
body, displacement, options)` atomically computes and queues the target using
one Radiant host operation. It returns the geometric result immediately; the
existing coordinator applies the target on the next physics tick. This keeps
the final transform with the existing physics owner (**S12.1.5v2 / D5.5.3**).
The live `query` form only computes the target. Compatible collider/camera edits
retain the world and tick. `character_controller` / `character_capsule` report
this admitted profile; future-motion controller CCD and explicit
dynamic pushing remain outstanding.

### Physical bones and ragdoll modes

`physics.bind_bone(bone, body_id, options)` binds an identified `bone` to a
same-scene body, including forward references. The equivalent attributes are
`physics-body`, `physics-offset` (body origin in bone coordinates), and either
`physics-rotation` (Euler XYZ radians) or `physics-quaternion` (x/y/z/w).
`physics-enabled` defaults to true. Each body can bind one bone; up to 1024
bindings are admitted. Authored bone ancestors must have rigid TRS transforms.

The physical bone world frame is `body_world * inverse(body_in_bone)`. It feeds
the existing skeleton palette and inverse bind matrices. The physical owner
supplies the complete rigid pose; animation continues independently as a
possible recovery destination (**S12.1.5v2 / D5.5.3**). Disabling a binding
restores authored/animated bone transforms while its body continues simulating.
Binding edits retain the existing world and clock. Frames add optional `bones`
records `{id,body,enabled,position,quaternion}`; disabled records have null pose
fields. Body selection filters these records, and trace quotas charge them.

Declare a live controller with
`physics.ragdoll(id, bone_ids, {mode: 'animated', 'recovery-duration': 0.5})`, or
an empty direct `ragdoll` scene child with those attributes. HTML `bones` is a
whitespace-separated ID list. Up to 16 controllers, each with 1–64 bones, are
admitted; a bone can belong to one controller. Its bindings must be enabled and
refer to authored dynamic bodies without CCD.

- `animated` uses position-kinematic bodies, zero collision masks and suspended
  touching constraints. Each shared tick samples the current animation and
  targets `bone_world * body_in_bone`.
- `physical` restores authored dynamic roles, masks and constraints. Activation
  retains the last achieved body poses and measured linear/angular velocities.
- `recover` captures the achieved physical poses and blends toward the moving
  animation destination over `recovery-duration` seconds, using shortest-arc
  quaternion interpolation. It then follows animation. Editing to `animated`
  requests an immediate snap; choose `recover` for a gradual handoff.

Recovery duration lies in `(0,60]`. Animated destinations must stay rigid;
fixed and kinematic body ancestors are supported. Pending kinematic parent
targets are sampled for the upcoming tick. Physical bone ancestors must belong
to the same controller or be fixed. Dynamic/cross-controller physical ancestors
require a later coupling profile. Script chooses modes; native playback supplies pose
and solver transitions, without gameplay decision algorithms.

Live physics snapshots add `ragdolls` records
`{id,mode,requested,elapsed,weight}`. Completed recovery reports `mode: animated`
while retaining `requested: recover`. Compatible mode edits retain the world,
clock and unrelated state. Broken constraints stay broken through suspension.
Explicit physics steps with controllers run animation before physics through
the shared coordinator; reset samples authored animation at zero. Scene seek
replays the **current authored description** from zero through a separate
animation mixer and world, then adopts both after success. It reconstructs
authored modes rather than historical script commands. Replay emits no game
cues; failure keeps the previous world, mixer and displayed poses. Pure `physics.simulate`
accepts physical rigs; animated/recovery batch simulation requires a later
shared animation sampler and currently returns an error. `physics.validate`
checks all controller descriptions. Dynamic pushing/future-motion coupling and
joint/CCD coupling still leave full M3 incomplete.

## Batch simulation and queries

| Function | Result |
|---|---|
| `physics.validate(scene)^` | `true`, or a propagated validation error |
| `physics.dynamics(scene, options)^` | [Joint-space state and analysis](#reduced-coordinate-dynamics) |
| `physics.simulate(scene, options)^` | `{engine, timestep, ticks, frames, events}` |
| `physics.query(scene, requests)^` | Array of initial-scene query results |
| `physics.trajectory(trace, body)` | Body samples with `tick` and `time` |
| `physics.chart_data(trace, options)` | Records containing position, height, speed and mass |
| `physics.energy(trace, body, gravity)` | Translational kinetic and uniform-gravity potential terms |
| `physics.tracks(trace, body, target)` | Position and quaternion animation tracks for a visual target |

The native spellings are `physics_validate(scene)`,
`physics_simulate(scene, options)` and `physics_query(scene, requests)`.
They return error values on invalid input. Package wrappers expose the
corresponding error channel with postfix `^`.

Simulation options are `steps` (default 120, at most 100000), `sample_every`
(default 1), `bodies` (selected IDs) and `commands`. Frames include tick zero
and the final tick. Playback state and frame pacing do not affect a batch run.
The trace has a limit of one million sampled body records and 65536 events.

Commands use `{type, body, value}` records. Supported types are `impulse`,
`force`, `torque`, `velocity`, `angular_velocity`, `teleport`, `target`, `wake`
and `gravity`.
Teleport/target commands supply `position` and optionally `rotation` or
`quaternion`. `point` supplies an application point; `local:true` selects
body-local vector/point coordinates. An omitted point means centre of mass.
A force or torque applies to the next tick; an impulse applies once.

Scheduled batch commands have the form
`{tick: 0, commands: [{type: "impulse", body: "ball", value: [1,0,0]}]}`.
They run immediately before the named tick's integration step.

Queries use `type:"ray"`, `type:"point"` or `type:"aabb"`. Rays supply
`origin`, `direction` and `distance`; direction is normalized, so distance is
in scene units. AABB queries supply `origin` and full `size` and are explicitly
broad-phase tests. Each request returns its nearest/first matching collider
record, or `null`. Use `sensors:true` to include sensors. Initial-scene queries
do not advance physics; live queries use the current scene world.
Point and ray tests use the actual sphere, oriented box, capsule, convex hull
or triangle surface. A point matches a mesh/heightfield only on its surface
within numerical tolerance, independently of sidedness. AABB tests retain their broader meaning.

`{type:"distance", collider_a:"a-shape", collider_b:"b-shape"}` measures a
named pair of colliders using shared exact rounded-feature witnesses or bounded
GJK for polyhedral pairs.
For one mesh/heightfield and one convex solid, BVH traversal finds the nearest
triangle witnesses. Surface distances are geometric and ignore sidedness;
mesh/mesh distances report an unsupported-operation error. The
result adds `point_b` and `overlapping`: `point` and `point_b` are closest
witnesses on A and B when separated. `distance` is nonnegative and `normal`
points from A toward B when separated.
The `body`/`collider` fields identify B. Intersection or contact within the
numerical tolerance returns zero distance, `overlapping:true` and a zero
normal; witnesses may be interior points in that case. This is not a signed
penetration-depth query. Explicit pairs include
sensors and ignore collision-group filtering. Unknown IDs, numerical failure,
stalled convergence or the 128-iteration budget produce errors, not misses.

### Exact overlaps, casts and all-hit output

`{type:"overlap",collider_a:"probe-shape"}` tests an existing convex source
collider against eligible targets using exact geometry. The source can be a
sphere, capsule, box or hull. `offset:[x,y,z]` translates its sampled pose in
world coordinates without changing its body. Surface overlap is geometric and
ignores mesh sidedness. Every collider on the source body is excluded.

`{type:"cast",collider_a:"probe-shape",direction:[1,0,0],distance:10}` sweeps
that source in a straight line with fixed orientation against sampled target
poses. Targets include convex shapes and mesh/heightfield environments. Casts
honor surface sidedness and suppress coplanar internal seams. Direction is
normalized; zero travel permits a zero direction. `offset` has the same meaning
as for overlap. Cast results add `point_b`, `fraction`, `initial_overlap` and
`iterations`. Distance is travelled distance and fraction is in `[0,1]`. The
normal points outward from the target toward the source. Initial overlap gives
zero distance/fraction and a zero normal. `max_iterations` is an integer from
1 to 128 (default 128); exhaustion or stalled convergence reports an error.

Add `all:true` to any query to return an array of hits instead of one hit or
`null`. Results contain one hit per eligible collider, sorted by distance then
native collider identity; a mesh contributes one collider hit. No hits gives
`[]`. `max_hits` is an integer from 1 to 65536 (default 65536); exceeding it
reports an error rather than truncating. A request batch also admits at most
65536 output hit records. The existing 8192 triangle-test budget applies across
mesh targets in each query.

Queries exclude sensors by default; `sensors:true` includes them. Optional
`groups:{membership,filter}` uses the same bidirectional bit masks as collider
filtering (both default to all bits). Explicit named distance pairs retain their
unfiltered behavior. Exact overlap records add `point_b` and `overlapping`.
All these queries are read-only in batch and live scenes (**S12.1.1v3 /
D10.1.7**); they neither advance the clock nor apply a cast's movement.

### Native inline sphere queries

The shared C/C++ `PhysicsQuery` additionally admits a positive `radius` for
`PHYSICS_SHAPE_OVERLAP` and `PHYSICS_SHAPE_CAST` with `collider_a == 0`.
It constructs a query-only sphere at world `origin`, without inserting a body
or collider. Existing collider-source queries keep their translation-offset
interpretation of origin. `exclude_body` optionally skips one known body for
all query kinds; unknown IDs and ambiguous/invalid inline descriptions reject.
Nearest/all-hit ordering, filtering, surface sidedness, iteration and triangle
limits are unchanged. The Lambda query surface above continues to use named
source colliders. Native Scene3D CPU particle collision uses inline probes
(**S12.1.5v2 / D9.1.1–D9.1.3 / D9.5.6**); see
[the particle collision contract](Lambda_Packages.md#native-cpu-particle-scene-collisions).

## Live scenes

Set `<physics state:'playing'>` for automatic fixed-step playback. The default
is paused. The document owns the world and rendering consumes its poses;
camera edits, repaint, resize and graphics-context recovery preserve simulation
state (**D5.5.1 / S12.1.5v2**). So do template re-renders. An authored edit
overrides only what it changes: a new gravity, body position or velocity takes
effect as a command, and damping, gravity scale and collider changes are applied
in place, all without resetting the tick. This includes valid capsule radius,
height, convex/mesh vertices, mesh indices, height samples, cell size, sidedness
and shape edits. Compatible rejected geometry edits
report an error while preserving the previous owned world and simulated state;
unchanged geometry does not wake sleeping bodies (**S12.1.5v2**).
Compatible body motion-role edits also retain the world, clock and achieved
pose. Activating dynamics keeps measured kinematic linear/angular velocity.
Linear velocity follows the mass centre, including offset colliders rotating
under a position target. Velocity-kinematic parent prediction and integration
share that same mass-centre/origin convention.
Changing roles discards pending targets and forces/torques from the previous
role. Entering `fixed` stops both velocities. Geometry, constraints, roles and
authored pose/velocity commands validate and commit together, so an invalid
whole transition keeps the old world and its readable snapshots. Inactive
joints can connect kinematic/fixed bodies; an active unbroken constraint still
requires a dynamic endpoint. Nonzero velocity commands on fixed bodies reject.
These role changes use the native full-descriptor `physics_reconfigure` path;
the legacy `physics_configure` geometry/property API still requires unchanged
motion roles. Adding/removing bodies or colliders, changing collider ownership,
or changing the timestep, iterations or
length scale, restarts the world from the new authored state.

Import `lambda.physics.scene` for procedural `play`, `pause`, `reset`, `step`,
`snapshot`, `events`, `command` and `query` helpers. These call the existing
Radiant host boundary (**D9.5.6v2**) using a scene DOM node. `snapshot` returns
`{tick,time,bodies}`. By default, `command(node, commands)` returns the same
snapshot after applying the batch. Use `command(node, commands, false)` to
receive `true` on success and avoid building the snapshot. Both forms report
command errors. JavaScript calls to exported Lambda procedures return
Promises and must await their result.

Contact/sensor notifications are queued after solver execution as
`physicscontactstart`, `physicscontactend`, `physicssensorenter` and
`physicssensorexit` events on the scene root. Their `detail` contains tick,
body IDs and collider IDs. Trace events use `contact-start`, `contact-end`,
`sensor-enter` and `sensor-exit` type strings.

Open the Scene3D index and choose a physics experiment:

```sh
./lambda.exe demo scene3d
```

The index has direct tiles for a 32-tile domino cascade, a zero-gravity compound-body
chamber, a kinematic marble sorter with sensor counters, and a restitution
comparison with native trajectory charts. Each has playback controls and an
orbit camera. See the [demo guide](../test/demo/scene3d/physics/README.md).

The original minimal example is also available:

```sh
./lambda.exe view test/demo/scene3d/physics/rigid.ls
```

The current profile has discrete sphere/box/capsule/convex contacts, fixed and
kinematic mesh/heightfield environments, sleeping, compound mass properties and
native exact overlaps, translation casts, sorted all-hit queries and the
single-sphere CCD and joint profiles above. Broader CCD, dynamic concave meshes,
2D and deformable bodies require later engine stages. Unsupported requests
return errors. Scoped headless live-world system functions remain gated on
the lexical cleanup contract in **S12.4.2–S12.4.3**.

See the [design](../vibe/Lambda_Pkg_Physics.md),
[initial implementation record](../vibe/impl/Lambda_Impl_Physics.md) and
[Scene3D gaming progress](../vibe/impl/Radiant_Impl_Scene3D_Gaming.md).
