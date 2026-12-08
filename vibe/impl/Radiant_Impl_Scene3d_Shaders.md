# Scene3D GPU shaders and simulation — implementation plan

**Status:** SH1–SH7 approved by the user 2026-10-27; SH8 (pictures) approved 2026-12-08 for the Canyon mirror ball. M1 committed as 83516dde4; M2 delivered by the effects work (7a4d19af0); M3–M5 built 2026-10-27 on branch `worktree-scene3d-sim`. See §7.

**Driving case:** port the three.js butterfly swarm (`temp/butterflies/index.html`) to a native Lambda Scene3D demo: a large swarm in the centre and a right-hand column of three single butterflies whose wing pattern, flex, curl and flap settings the reader changes live with sliders.

## 1. Division of labour

Lambda plays the role three.js plays in a browser: it describes the scene, the materials, the shader sources and their parameters, and reacts to events. The GPU does the heavy work: shading, per-vertex wing deformation and the per-frame swarm simulation. Lambda never loops over butterflies per frame, and the engine gains no butterfly-specific C++ code — only general, declarative GPU capabilities any scene can use.

This stays inside the existing design (`vibe/radiant/Radiant_Design_WebGL.md`): scenes remain declarative elements updated through the normal Lambda view/DOM path (§7 "Execution and frame scheduling"); time still comes from the shared SVG/3D playback engine (S12.1.1v2, §8 Phase III), so there is no new animation loop; shader text is desktop GLSL compiled by the driver (§6).

## 2. What the native renderer has today

Read from `radiant/scene3d.cpp` and `radiant/gl_core.cpp`:

- One fixed program (`scene3d_vertex_shader` / `scene3d_fragment_shader`) draws every mesh: basic or Lambert shading, one texture on unit 0, skinning palette on unit 1, two morph targets.
- `<mesh instances>` carries only 4×4 matrices (locations 4–7, divisor 1). No other per-instance data.
- Any document mutation (`mutation_epoch`) re-runs `scene3d_compile`, which destroys and rebuilds every GPU resource of the scene. Playback (`Scene3dAnimationState`) and physics survive by structural matching; GPU resources do not.
- Each changed frame renders into an MSAA sRGB target and is read back as an `ImageSurface`.
- The GL core underneath already supports what this plan needs: arbitrary GLSL programs (`native_gl_program`), uniform reflection, instanced attributes (`NativeGlAttribute.divisor`), RGBA32F textures (`native_gl_data_texture`), and the full WebGL2 command surface used by LambdaJS.

## 3. Proposed vocabulary

### 3.1 Shader material

```lambda
<material id: "wing", type: 'shader', side: 'double', 'alpha-to-coverage': true,
    vertex: wing_vertex_glsl, fragment: wing_fragment_glsl,
    uniforms: {time: 0.0, flex: 0.55, curl: 2.6, atlas: "wing-atlas", swarm: "swarm.position"}>
```

- `vertex` / `fragment` are GLSL bodies. The host prepends `#version 330 core`, the standard inputs (`position`, `normal`, `uv`, `color`, `instance_matrix`), and the standard uniforms (`projection_matrix`, `view_matrix`, `model_matrix`, `camera_position`), like three.js `ShaderMaterial` (**SH1**).
- `uniforms` map: number → `float`; 2/3/4/9/16 numbers → `vec2`/`vec3`/`vec4`/`mat3`/`mat4`; a colour string → linear `vec3`; a string naming a `<texture>` or a `<simulation>` variable → `sampler2D`. Up to eight samplers. The program's reflected uniforms must match these declarations; a mismatch is a scene diagnostic, never a silent default.
- Uniform values are animatable with ordinary keyframe tracks (`"wing.uniforms.time"`), so a looping clip drives `time` through the shared playback engine (**SH2**).
- `alpha-to-coverage` turns texture alpha into MSAA coverage for cut-out wings without depth sorting.

### 3.2 Instances without matrices, and per-instance data

```lambda
<mesh geometry: "wing-grid", material: "wing", 'instance-count': 4096,
    'instance-data': {seed: seeds, species: species}>
```

- `instance-count` draws N instances whose matrix is identity; the vertex shader places them, typically from `gl_InstanceID` and a simulation texture.
- `instance-data` adds named per-instance attributes (1–4 floats each, inferred from length ÷ count), bound at locations 8+ for shader materials only (**SH3**). The butterfly demo can also derive everything from a hash of `gl_InstanceID`, keeping Lambda's arrays small.

### 3.3 Textures drawn by Lambda

Lambda paints the 16-species wing atlas as SVG (paths, gradients, eyespots), and Radiant rasterizes it into a GPU texture (**SH4**):

```lambda
<texture id: "wing-atlas", width: 2048, height: 2048, <svg viewBox: "0 0 2048 2048", ...species>>
```

Today `scene3d_texture` rejects SVG images. The change rasterizes inline (or `src`) SVG through the existing SVG renderer at the declared size, with mipmaps.

### 3.4 GPU simulation (GPGPU)

```lambda
<simulation id: "swarm", width: 64, height: 64, uniforms: {time: 0.0, attractors: [...]},
    <variable name: "velocity", initial: velocities, shader: velocity_glsl>
    <variable name: "position", initial: positions, shader: position_glsl>>
```

- Each variable is an RGBA32F ping-pong texture pair (`width × height` texels, one record per butterfly). Each step renders every variable in order with a full-screen pass whose fragment shader reads all variables' current textures (as samplers named after them) and writes the next value: the three.js `GPUComputationRenderer` model.
- The simulation steps when its `time` uniform advances (driven by a clip track like any uniform): `delta` = new − old time, clamped; time moving backwards resets to `initial` (**SH5**).
- Materials sample a variable through a uniform naming `"swarm.position"`.
- State persists across reprojection while the simulation's structure (size, variable names, shader text, initial data) is unchanged, matched like physics and playback are today. Slider-driven uniform changes therefore never reset the swarm (**SH6**).

### 3.5 Retained GPU resources

Compiled programs move to an entry-level cache keyed by shader source, so a template re-render after a slider move reuses them instead of recompiling. Simulation textures live in the entry beside physics and playback. The rest of the projection rebuild stays as today; measure it before optimizing further.

## 4. The demo built on it

`test/demo/scene3d/butterflies/butterflies.ls`, a new tile in the Scene3D collection:

- **Centre:** one `<scene>` with the swarm: a wing-grid geometry (12 × 8 cells), the shader material (flap, span-wise curl, chord-wise lag, size-scaled flex — the same model as the three.js page), 4,096 instances, and the `swarm` simulation (curl noise, five wandering attractors, group switching, all in GLSL).
- **Right column:** three small `<scene>` viewports, each with one butterfly from a chosen species, circling slowly. Under each, sliders for species, flex, curl, chord lag, flap speed and flap amplitude. The sliders are Lambda view state; each change re-renders the template and only the uniforms change (**SH7**: three single-butterfly viewports plus the swarm makes 4 of the 8 allowed viewports per document).
- The settings start from the three tuned presets (stiff small, medium, large and very flexible).

## 5. Milestones

| # | Outcome | Acceptance |
|---|---|---|
| M1 | Shader material, `instance-count`, `instance-data`, named samplers, `alpha-to-coverage`, animatable uniforms, program cache | A fixture of instanced quads flapping under a `time` track renders at fixed times; malformed GLSL and uniform mismatches produce diagnostics; a uniform-only re-render does not recompile |
| M2 | SVG textures rasterized into GPU textures | A Lambda-generated SVG atlas renders on a textured quad; pixel checks on two cells |
| M3 | `<simulation>` ping-pong passes, persistence, sampling from materials | A deterministic particle advection matches expected positions after N steps; a uniform change keeps state; a shader change resets it |
| M4 | Butterfly demo page, index tile, README | Swarm and three tunable butterflies render; each slider visibly changes its butterfly; capture for the tile preview |
| M5 | Documentation and gates | `Radiant_Design_WebGL.md` §4 vocabulary, scene3d package helpers, `doc/Lambda_Packages.md`; `test-radiant-baseline` and the scene3d tests pass |

Verification budget: scene3d unit and integration tests in the edit loop; release-build frame timing for the swarm (readback of a ~1000 × 600 retina frame is the known Phase I cost, §12); `make test-radiant-baseline` at M3 and M5.

## 6. Decisions for the user

- **SH1** Host-prefixed GLSL bodies (three.js `ShaderMaterial` style) rather than full raw sources.
- **SH2** Shader `time` comes from keyframe tracks on the shared playback engine, not a new host clock.
- **SH3** `instance-count` and named `instance-data` attributes, for shader materials only.
- **SH4** Lambda paints the wing atlas as inline SVG, rasterized by Radiant into a texture.
- **SH5** A `<simulation>` element (ping-pong RGBA32F variables) that steps on its `time` uniform and resets when time goes backwards.
- **SH6** Simulation state and compiled programs survive reprojection while their structure is unchanged.
- **SH7** The page uses four `<scene>` viewports: the swarm plus three single butterflies.
- **SH8** A `<picture>` element (three.js render target): its groups and drawables are drawn every rendered frame into a retained texture that materials and postprocessing shaders sample by naming its ID. Driving case: the Homer Canyon port's mirror ball, which draws the canyon bent into its own picture each frame.

## 7. Progress

### M1 — shader material, instances, animatable uniforms (built 2026-10-27)

Implemented in `radiant/scene3d.cpp` on top of the PBR/shadow renderer (`Radiant_Scene3d_PBR_Shadows.md`):

- `<material type:'shader'>` (`scene3d_shader_material`): `vertex`/`fragment` bodies, `side`, `transparent`, `alpha-to-coverage`, and a `uniforms` map of at most 32 entries (numbers, up to 256-number arrays, `#rrggbb` colors converted to linear, or texture IDs; at most 8 samplers). Names are GLSL identifiers under 23 characters, not `gl_*`, and not one the prefix declares.
- The host prefix (`scene3d_shader_common`, `scene3d_shader_inputs`) is `#version 330 core`, the built-in vertex layout (locations 0–3, `instance_matrix` 4–7, `tangent` 14), the camera uniforms `model_matrix`, `view_matrix`, `projection_matrix` (the lens alone; the new `Scene3dPass.clip`), `camera_position`, and `out vec4 fragment_color`. `#line 1` keeps driver line numbers in the authored body.
- Linking reflects the program's active uniforms (`scene3d_shader_validate`): each needs an authored value of its GL type (float, vec2–4, mat4, sampler2D, or arrays of the numeric ones). Diagnostics: `shader material: <driver log>`, `shader uniform <name> has no value / needs a texture / has an unsupported type / does not match its declared type`.
- `instance-count` and `instance-data` on meshes (`scene3d_mesh`); the identity matrix serves all instances through a divisor of N. Shader meshes stay one draw record, are not depth-sorted or split by winding, and never cast shadows (`scene3d_casts`): the depth pass cannot run their vertex stage.
- SH2: `scene3d_animation_initial` binds `uniforms.<name>` on materials through the shared reader `scene3d_uniform_numbers` (`scene3d_source.hpp`); `scene3d_refresh_pose` restarts each uniform from its authored value and applies playback.
- SH6 (**D5.5.1–D5.5.3 / D9.5.6v2**): `Scene3dEntry.shader_programs` grows with the linked programs keyed by source hash; a successful projection prunes the ones it no longer uses, and a failed projection rolls back new entries. The cache has no separate program-count limit; the shared graphics resource budgets and driver still apply. `Scene3dStats.shader_links` / `shader_programs` expose it to tests.
- `NativeGlDraw.alpha_to_coverage` (`gl_core`) enables `GL_SAMPLE_ALPHA_TO_COVERAGE` for one draw.
- The package validator (`lmd/package/scene/model.ls`) mirrors these rules, including the uniform track paths `<material>.uniforms.<name>` and `<mesh>.material.uniforms.<name>`; `lambda.scene.shader_material(vertex, fragment, uniforms, options)` builds the element.

At M1, `mat3` uniforms and skinned or morphed shader geometry were unsupported. Skinning was subsequently added as described below; morph targets and `mat3` uniforms remain unsupported.

Evidence: `Scene3dTest.ShaderMaterialPlacesInstancesAnimatesUniformsAndKeepsItsProgram` (`test/scene3d/shader-material.ls`, 24 events, 19 assertions): three instances placed from `instance-data` sample exact texture quadrants; a `time` track at π closes them; a template re-render changing only `flex` reopens them with `shader_links` unchanged; four malformed scenes report their diagnostics; a minimal shader draws. `test/lambda/scene3d/shader.ls` covers the package validator (16 cases).

### M2 — SVG textures (delivered by 7a4d19af0)

The Scene3D effects work rasterizes SVG textures through the shared SVG image renderer, from a file or a `data:` URL, at the texture's `width`/`height` within `max-size`, and uploads a straight-alpha copy. `lambda.scene.effects.svg_texture(svg, options)` serializes a Lambda-built `<svg>` element into such a `data:` URL, so a Lambda-painted atlas reaches the GPU without a file, which is SH4's intent. Inline `<svg>` children of `<texture>` were therefore not added. A mipmapped `min-filter` (9987) builds mipmaps (`native_gl_texture`), which the small butterflies need.

### M3 — GPU simulation (built 2026-10-27)

- `<simulation>` / `<variable>` (`scene3d_simulation`, `scene3d_build_simulations`): built before projection so material uniforms can name them; matched by a structural key (id, size, timestep, variable names, shaders, initial records) and kept in `Scene3dEntry.simulations` across re-projections (SH6); `scene3d_simulation_prune` releases the ones a successful projection no longer declares; context loss releases them all.
- Each variable owns two exact float targets: `native_gl_float_target(..., exact)` now makes RGBA32F nearest-sampled targets, and `native_gl_float_target_update` uploads whole records (`gl_core`). A pass draws one full-screen triangle per variable (`scene3d_simulation_pass`); every variable reads the previous step's records, as `GPUComputationRenderer` does. The host prefix declares `resolution`, `delta`, every variable's sampler and `fragment_color`; `#line 1` keeps driver line numbers.
- `scene3d_simulations_advance` runs after the pose refresh in `scene3d_snapshot`: fixed steps toward the `time` uniform (at most 240 per frame, then resynchronize); a rewind beyond the step tolerance restarts from the initial records. `Scene3dStats.simulation_steps` counts steps.
- Shared with M1, not duplicated: `scene3d_shader_uniforms` parses both uniform maps (samplers only for materials: texture IDs or `"<simulation>.<variable>"`), `scene3d_shader_validate` takes the host-bound names, `scene3d_refresh_uniforms` applies playback to both. `scene3d_shader_name` distinguishes the material and simulation reserved names, so a variable may be called `position`.
- Package: `lambda.scene.simulation(id, width, height, variables, uniforms, options)` and `variable(name, shader, initial)`; the validator mirrors the engine (`check_simulation`, `check_sampler`, `<simulation>.uniforms.<name>` tracks).

Evidence: `Scene3dTest.GpuSimulationStepsKeepsStateAcrossUniformRerendersAndRestartsOnRewind` (`test/scene3d/simulation.ls`, 32 events, 25 assertions): four particles drift by a second variable's velocities; eight 0.25 s steps at time 2 lift them one unit; a template re-render changing only `speed` keeps the state and takes no steps; time 2.5 adds one step at the old and one at the new velocity; rewinding to 0.5 restarts from the initial records; three malformed scenes report their diagnostics. `test/lambda/scene3d/simulation.ls` covers the validator (14 cases).

### M4 — the Butterflies demo (built 2026-10-27)

`test/demo/scene3d/butterflies/` ports `test/html/butterflies.html` to a native page, the first tile of the Scene3D collection:

- `mod_atlas.ls` paints the sixteen species as one SVG (clip paths, radial gradients, veins, margins, spots, eyespots, speckles hashed for symmetry), a port of the HTML page's canvas painters. `effects.svg_texture` turns it into a 2048 × 2048 `data:` texture with mipmaps (`min-filter` 9987), shared by all four viewports.
- `mod_glsl.ls` composes the GLSL from shared chunks: per-butterfly traits hashed from the record index (size class, species by the atlas's weights, cluster, offset, speed, pull), the flexible wing (span curl against the stroke, hindwing lag, size-scaled flex), gradient-noise curl flow and five Lissajous attractors. Records start empty (`w = 0`) and spawn on their first step, so the simulation needs no initial arrays and a rewind respawns the swarm.
- `butterflies.ls` draws the 64 × 64 swarm with one shader material (`instance-count` 4096, `alpha-to-coverage`) and three single-butterfly cards whose sliders (species, flex, curl, hindwing lag, flap speed, flap height) are view state feeding uniforms. A three-second head start (the time track starts at 3) opens the swarm mid-flight.

Evidence: `Scene3dTest.ButterfliesSwarmFliesAndSlidersRetuneOneWing` (20 events, 16 assertions): at least 150 simulation steps on open; a species slider re-renders only its card with different pixels, a new projection and no relink; the swarm is neither re-projected nor relinked. The collection tests (`Scene3dCollection*`) now count 13 tiles and round-trip through the new one. Rough cost on the debug build (`-O3 -g`, headless scale 1, event-harness overhead included): about 9–10 ms per swarm frame (one simulation step, 4,096 flexing butterflies, 760 × 600 readback); no release measurement was taken in the worktree.

### M5 — documentation

`Radiant_Design_WebGL.md` §4 gained the shader-material, instance and `<simulation>` vocabulary; `doc/Lambda_Packages.md` §27 has a "Shader materials and GPU simulations" subsection with a validated example; `test/README.md`, `test/demo/scene3d/README.md` and the demo's README list the new cases. Limits at M5 included the lack of shader shadows and deformation; subsequent work added shader shadows and optional skinning. Remaining limits include morph targets and `mat3` uniforms; a looping time track restarts a simulation at the loop; the per-frame readback (Phase I presentation) dominates large viewports.

Qualification (2026-10-27, worktree, debug build): `make test-scene3d` passes 98/98 view cases and 44 native units after two older collection tests were updated from 12 to 13 tiles. `make test-radiant-baseline` reported failures that are all independent of this work: the video and media/jQuery UI fixtures need the tracked `test/media` and `test/jquery-ui` links, which do not resolve inside `.claude/worktrees/`; the layout failures (`wpt-css-sizing` 6, `wpt-css-text` 1, `wpt-css-inline` 1), `CssCascadeMemory.PageLoadAndRecascadeStayWithinBaseline` (identical byte counts) and `dom_browser_global_profile` (8/10) reproduce identically with this branch's `radiant/` changes reverted to master `e18e28acc`.


### Pictures — SH8 (built 2026-12-08)

- `<picture id width height mipmaps? background?>` holds groups and drawables only (`SCENE_LAYER_PICTURE`). `scene3d_find_pictures` collects at most four before materials are built, so a sampler uniform can name one (`Scene3dShaderUniform.picture`). The ID has no dot, since a dotted name is a simulation variable. Width and height are integers from 1 to 4096. `mipmaps` defaults to false and `background` to transparent. A picture cannot sit inside an environment, an LOD or another picture.
- `scene3d_picture_prepare` keeps one RGBA16F target with depth per picture (`Scene3dEntry.picture_targets`), reused while its size and mip flag are unchanged and reset on context loss. `native_gl_float_target(..., mipmaps)` allocates the full chain, and `native_gl_float_target_mipmaps` regenerates it.
- `scene3d_draw_pictures` runs every rendered frame after the shadow maps and particle sorting and before the view. It copies the view pass, with its camera, lights, shadow maps and fog, at tone 0 (linear). It draws each picture's visible meshes opaque then transparent without culling, because a picture's vertex shaders may place content anywhere, then rebuilds the mips. Standard materials in a picture take the scene's light table (`scene_needed`, `needs_lights`). Picture content never casts shadows or shapes the shadow frustum. A transmissive material in a picture falls back to the background, as it does without a capture.
- A picture's own content sampling it is a diagnostic (`scene3d_mesh`), so no feedback loop can form. A picture sampled by an earlier picture's content reads the previous frame.
- Package: `lambda.scene.picture(id, width, height, children, options)`. The validator mirrors the engine (`check_picture`, `picture_content`, `check_sampler`).
- Tests: `make test-scene3d-picture` (`radiant/test/fixtures/scene3d/picture.ls`) checks a picture's centre, edge and 1×1 mip level through a sampling material, that the content stays out of the view, context-loss recovery, the flat (no mipmaps) mode and five refused scenes. `test/lambda/scene3d/picture.ls` covers the package rules.

### Custom shader skinning

The optional `skin-input` profile exposes a host-owned
`scene_skin_matrix()` in the vertex stage, using the existing animated bone
palette. It returns identity for an unskinned mesh, and the same transform is
available in visible and shader shadow-caster passes. This reserves attribute
locations 8 and 9, so the profile rejects `instance-data`. Shader morph
targets remain unsupported. Palette ownership follows D5.5.1–D5.5.2.

`make test-scene3d-shader-skin` compares native and custom shader positions
with blended high-index bones at rest and while moving, compares their animated
shadows, and tests invalid opt-in flags, reserved names, conflicting instance
data, absent opt-in and morph targets. The package validator has matching
cases. Aquaria's original crab and shrimp rigs also match their original
Three.js silhouette samples through this profile.

The animation mixer and scene adapter now grow their property binding tables
with the scene, rather than capping the scene at 1,024 properties. Property
lookup uses chained buckets; clip-rebuild matching and command staging use
dynamically sized scratch storage (D5.5.1–D5.5.2). The existing 256-action
and per-clip channel limits remain. `test-scene3d-animation-bindings` checks
1,400 properties across two clips, a keyframe edit and a playback command.
