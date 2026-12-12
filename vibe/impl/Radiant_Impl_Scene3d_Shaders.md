# Scene3D GPU shaders and simulation — implementation plan

**Status:** SH1–SH7 approved by the user 2026-10-27; SH8 (pictures) approved 2026-12-08 for the Canyon mirror ball; SH9–SH14 (geometry attributes, cascaded shadow and environment inputs, joint simulations, simulation samplers, step time) built 2026-12-08; SH15 (coupled simulations) and SH16 (postprocessing targets) built 2026-12-09, SH17 (target options) 2026-12-10, and SH18 (after-view pictures) 2026-12-11, for the Kelp port under the user's "extend Radiant" ruling; the same day SH8's limit rose from four pictures to eight (Kelp: three caustic pictures, the marine snow, the reef's soft shade). M1 committed as 83516dde4; M2 delivered by the effects work (7a4d19af0); M3–M5 built 2026-10-27 on branch `worktree-scene3d-sim`. See §7.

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
- **SH9** A buffer geometry's `attributes` map: per-vertex shader streams under GLSL names, imported from glTF `_NAME` attributes. Driving case: the Kelp port's pigment, tissue and blade coordinates.
- **SH10** `shadow-input:'cascaded'` gives a shader material or linear effect the first cascaded directional light's cascades. Driving case: the Kelp port's tissue material, which reads three's two-cascade `SunLight`.
- **SH11** `environment-input:true` gives a shader material the prefiltered environment atlas and a lookup helper. Driving case: Kelp lights its tissue and fish from a PMREM of the water's radiance.
- **SH12** A simulation's own `shader` computes every variable in one pass through multiple render targets, writing `next_<name>` per variable; its variables then carry no shader. Driving case: Kelp's blade solver, one thread per blade in WGSL, which writes a blade's pose, velocity and joint frames together; per-variable passes would repeat its whole chain solve once per variable.
- **SH13** A simulation's uniforms may sample a texture or a variable of a simulation declared before it, never itself or a picture. Driving case: the blade solver reads its rest records from a data texture and the swimmer's stalk offsets from another simulation.
- **SH14** Every simulation pass receives `step_time`, the simulation time its step reaches (the clock plus one timestep), because the steps one frame takes share that frame's uniforms. Driving case: Kelp's blade solver reads the current at each step's own time, as main.js steps it at a fixed 1/50 s.
- **SH15** Coupled simulations: a simulation's samplers may name any other simulation of the scene, a later-declared one included, and the steps of all simulations run in one time-ordered sequence (the step that ends first goes first; ties go to the earlier declared), at most eight simulations a scene. Driving case: Kelp's fish and blades exchange contact forces each step (water-simulation.js: bin the fish, bend the blades against them, then swim the fish against the blades' reactions), which needs every pass to read the others' start-of-step records.
- **SH16** Postprocessing targets: `<target>` children of `<postprocessing>` are RGBA16F textures at a fraction of the raster or a fixed size, optionally mipmapped; one linear shader effect writes each (`output`) and only later effects sample it by ID. Effects per chain rise to sixteen. Driving case: Kelp's water composite, which reads the camera-scattering pyramid and the 1024 × 512 epipolar shaft table.
- **SH17** Target options: `antialias: false` on a scene renders one-sample targets, whose depth effects read as a `sampler2D`; `'depth-buffer': false` on a picture leaves its target without depth. Driving case: Kelp, whose source renders its scene pass with `samples: 0` and antialiases in its post chain, and whose caustic pictures need no depth. At 1280 × 800 the scene needed about 513 MiB of GL memory, over the 512 MiB budget; with both options it needs 429 MiB.
- **SH18** After-view pictures: a picture sized by `resolution-scale` to a share of the view's raster, drawn after the view's draws and before the postprocessing chain (`'after-view': true`), whose content may use shader materials with `'depth-input'` that read the view's finished depth. Driving case: Kelp's marine snow (marine-snow.js), 16,000 additive specks drawn in their own raster-sized pass after the water composite and hidden behind kelp and fish by a manual test against the scene depth. Verified against the source 2026-12-11: at three flight shots the port lights as many speck pixels as the source, at 0.98–1.00 of its brightness, 93–94% of them shared.

## 7. Progress

### M1 — shader material, instances, animatable uniforms (built 2026-10-27)

Implemented in `radiant/scene3d.cpp` on top of the PBR/shadow renderer (`Radiant_Scene3d_PBR_Shadows.md`):

- `<material type:'shader'>` (`scene3d_shader_material`): `vertex`/`fragment` bodies, `side`, `transparent`, `alpha-to-coverage`, and a `uniforms` map of at most 32 entries (numbers, up to 256-number arrays, `#rrggbb` colors converted to linear, or texture IDs; at most 8 samplers). Names are GLSL identifiers under 23 characters, not `gl_*`, and not one the prefix declares.
- The host prefix (`scene3d_shader_common`, `scene3d_shader_inputs`) is `#version 330 core`, the built-in vertex layout (locations 0–3, `instance_matrix` 4–7, `tangent` 14), the camera uniforms `model_matrix`, `view_matrix`, `projection_matrix` (the lens alone; the new `Scene3dPass.clip`), `camera_position`, and `out vec4 fragment_color`. `#line 1` keeps driver line numbers in the authored body.
- Linking reflects the program's active uniforms (`scene3d_shader_validate`): each needs an authored value of its GL type (float, vec2–4, mat4, sampler2D, or arrays of the numeric ones). Diagnostics: `shader material: <driver log>`, `shader uniform <name> has no value / needs a texture / has an unsupported type / does not match its declared type`.
- `instance-count` and `instance-data` on meshes (`scene3d_mesh`); the identity matrix serves all instances as four constant attribute columns (since 2026-12-11; a one-matrix buffer stepped with a divisor of N ran on macOS GL's CPU vertex path, RI-325). Shader meshes stay one draw record, are not depth-sorted or split by winding, and never cast shadows (`scene3d_casts`): the depth pass cannot run their vertex stage.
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

- `<picture id width height mipmaps? background?>` holds groups and drawables only (`SCENE_LAYER_PICTURE`). `scene3d_find_pictures` collects at most eight (four until 2026-12-11, when the Kelp needed three caustic pictures, the marine snow and the reef's soft shade) before materials are built, so a sampler uniform can name one (`Scene3dShaderUniform.picture`). The ID has no dot, since a dotted name is a simulation variable. Width and height are integers from 1 to 4096. `mipmaps` defaults to false and `background` to transparent. A picture cannot sit inside an environment, an LOD or another picture.
- `scene3d_picture_prepare` keeps one RGBA16F target with depth per picture (`Scene3dEntry.picture_targets`), reused while its size and mip flag are unchanged and reset on context loss. `native_gl_float_target(..., mipmaps)` allocates the full chain, and `native_gl_float_target_mipmaps` regenerates it.
- `scene3d_draw_pictures` runs every rendered frame after the shadow maps and particle sorting and before the view. It copies the view pass, with its camera, lights, shadow maps and fog, at tone 0 (linear). It draws each picture's visible meshes opaque then transparent without culling, because a picture's vertex shaders may place content anywhere, then rebuilds the mips. Standard materials in a picture take the scene's light table (`scene_needed`, `needs_lights`). Picture content never casts shadows or shapes the shadow frustum. A transmissive material in a picture falls back to the background, as it does without a capture.
- A picture's own content sampling it is a diagnostic (`scene3d_mesh`), so no feedback loop can form. A picture sampled by an earlier picture's content reads the previous frame.
- Package: `lambda.scene.picture(id, width, height, children, options)`. The validator mirrors the engine (`check_picture`, `picture_content`, `check_sampler`).
- Tests: `make test-scene3d-picture` (`radiant/test/fixtures/scene3d/picture.ls`) checks a picture's centre, edge and 1×1 mip level through a sampling material, that the content stays out of the view, context-loss recovery, the flat (no mipmaps) mode and five refused scenes. `test/lambda/scene3d/picture.ls` covers the package rules.

### Geometry attributes — SH9 (built 2026-12-08)

Ported shaders such as Codevember day 17 (Kelp) read a dozen per-vertex floats (pigment, tissue, blade coordinates). The fixed lanes cannot carry them: the importer and engine clamp and encode `colors`, normalise `tangents` and flip UVs. SH9 adds named streams instead.

- `<geometry type:'buffer' attributes:{name:[...]}>` maps up to six GLSL names (`scene3d_shader_name`, material space) to 1–4 numbers per vertex. `scene3d_geometry_attributes` reads them after `scene3d_read_geometry`, so physics, particles and navigation never see them, into `Scene3dGeometrySource.attributes`. Skin and morph data take the same locations, so their geometries refuse attributes.
- `scene3d_pack_geometry` appends one attribute lane per stream after the built-in lanes of each interleaved vertex (`Scene3dGeometry.attributes`: name, components, offset). Such a vertex can be wider than the scratch `Scene3dVertex`, so it packs into its own buffer. The vertex buffer, its owner slots and geometry patches are unchanged. Only triangle topology accepts attributes, since drawables re-expand their vertices.
- `scene3d_mesh_vertices` binds attribute lanes from location 8, then the mesh's instance data. `scene3d_shader_program` takes the geometry and declares the same locations. Geometry patches compare the vertex inputs (`scene3d_same_vertex_inputs`: color width plus attribute names and widths) for layout reuse and relinking.
- `scene3d_mesh_record` refuses more than six attributes plus instance-data streams, duplicate names, and built-in `instance-colors` on attribute geometry, because the built-in program reads its colors at location 8. `SCENE3D_SHADER_INPUT_LIMIT` (`lib/scene3d_drawable.h`) is the shared limit.
- The glTF importer (`Gltf::application_attributes`) keeps each application-specific `_NAME` accessor of a static triangle primitive as the stream `NAME`, unflipped and in any component type, through `AssetColumn.attribute`. Large primitives partition the streams with their vertices. Skinned, morphed and drawable primitives, invalid names, matrices and streams past six stay ignored with a warning, as all were before. `format-gltf.cpp` writes each stream back as `_NAME`.
- Package: `check_geometry` and the drawable checks in `lmd/package/scene/model.ls` mirror the engine.
- Tests: `make test-scene3d-geometry-attributes` (`radiant/test/fixtures/scene3d/geometry-attributes.ls`) draws two instances whose colours depend on three attribute streams and two instance-data streams being at the right offsets and locations. It also checks context-loss recovery and four refused scenes (seven inputs, a wrong stream width, a points drawable, instance colours). `test/lambda/scene3d/geometry-attributes.ls` covers the package rules (14 cases); `ModelInputTest.SceneAssetKeepsApplicationAttributesAsShaderStreams` and `SceneAssetPartitionsApplicationAttributesWithTheirVertices` cover import, round trip and partitioning.

### Cascaded shadow input — SH10 (built 2026-12-08)

Three.js's `SunLight` (Kelp's sun) fits two cascades with the practical split, a bounding sphere per slice, texel snapping and a fade band of 10%, which is the fit Radiant's directional `shadow-cascades` already makes (`scene3d_cascade_frame`). Only shader access was missing: `shadow-input:true` reads the first single-map light alone.

- `scene3d_shadow_input` parses `shadow-input` as a boolean or `'cascaded'` (`Scene3dShader.shadow_cascades`, `Scene3dEffect.shadow_cascades`). The cascaded profile selects the first directional light with two or more cascades.
- Host names (`scene3d_shader_cascade_names`): `sampler2DShadow scene_shadow_cascade0`…`3`, `mat4 scene_shadow_matrices[4]`, `vec4 scene_shadow_ranges[4]`, and the shared `scene_shadow_params`, `scene_shadow_size`, `scene_shadow_active` and `scene_shadow_count`. A range holds the view depths where the cascade begins (−10¹⁰ for the first), ends and starts fading, as `SunLightShadow._cascadeData` records them, then the cascade's depth span in world units (from the matrix's depth row), so a shader can state its bias in metres. `scene3d_shader_shadow_type` validates declared types and accepts arrays trimmed below four.
- `scene3d_bind_shader_shadow` binds both profiles for materials and effects; it replaces the two copies of the single-map binding. Missing cascades bind the blank shadow map.
- Package: `check_shader` and `check_effect` in `lmd/package/scene/model.ls` accept `'cascaded'`; `SHADOW_NAMES` and `POST_RESERVED` hold the new names.
- Tests: `make test-scene3d-shader-cascades` (`radiant/test/fixtures/scene3d/shader-cascades.ls`) shades a long receiver with the visibility, the cascade read and the span. It checks near and far shadows and lit ground in both cascades, context-loss recovery, the inactive profile under a single-map light, and a refused over-long array. `test/lambda/scene3d/shader-light-inputs.ls` covers the package rules.

### Environment input — SH11 (built 2026-12-08)

- `environment-input:true` (`Scene3dShader.environment_input`) prefixes the fragment stage with Three.js r186's cube-UV reader (`scene3d_cube_uv`, moved ahead of the shader prefix) and `scene3d_shader_environment`. That declares `sampler2D scene_environment`, `scene_environment_intensity`, `scene_environment_active` and `vec3 scene_environment_radiance(vec3 direction, float roughness)`. The helper returns the atlas radiance times the scene's `environment-intensity`; roughness 1 is the diffuse level.
- The draw binds the atlas when the pass has an environment. Environment capture passes, and scenes without one, bind white with the flag at 0, so content that reads the environment while it is being captured sees none.
- Tests: `make test-scene3d-shader-environment` (`shader-environment.ls`) captures an environment whose content paints each direction as 0.5 + 0.5·d. Spheres read it sharp and at roughness 1. The fixture checks the sharp colours along four normals, the blurred centre, capture isolation, context-loss recovery, the inactive flag without an environment, and a refused host-owned name.

### Joint simulations — SH12 (built 2026-12-08)

Kelp's blade rod (blade-rod.js) solves a blade's eight sections as one chain and writes four quantities per joint. A fragment pass has no shared memory, so a record is one joint of one blade (21,988 × 9 records) and each recomputes its blade's chain; with one pass per variable that work would run four times over.

- `native_gl_begin_records(context, targets, count)` (`gl_core.cpp`) attaches 1 to `NATIVE_GL_DRAW_TARGETS` (4) float targets of one size to a context-owned framebuffer as colour attachments 0…k and sets the draw buffers; fragment output k writes the k-th. Attachments that still name the same target are not rebound, since ids never repeat. Releasing an attached target detaches it first, because GL keeps a texture attached to an unbound framebuffer allocated.
- `NativeGlContext.drawing` is now one id per draw target, and the feedback check refuses a draw that samples any of them.
- `scene3d_simulation` reads the simulation's `shader`. Under it every variable must omit its own, and no variable or uniform may be named `next_<variable>`. `scene3d_simulation_program` declares the samplers, `resolution`, `delta` and either `fragment_color` or `layout(location = k) out vec4 next_<name>`. The joint program is `Scene3dSimulation.program`. The structure key includes the joint text, and the pass draws once through `native_gl_begin_records`. `static_assert(SCENE_VARIABLE_LIMIT <= NATIVE_GL_DRAW_TARGETS)` ties the two limits.
- Package: `check_simulation` mirrors the rules; `variable(name, null, initial?)` omits the shader.
- Tests: `Scene3dTest.RecordTargetsTakeEveryOutputOfOneDrawAndRejectFeedback` (native unit) checks three outputs written in one draw, feedback through a non-first target, sampling outside the set, invalid sets (empty, repeated, mixed sizes, byte target, five), and release while attached. `GpuSimulationStepsKeepsStateAcrossUniformRerendersAndRestartsOnRewind` gains the `fall` scene: explicit Euler from rest, whose positions after four and eight steps only match if both outputs land in their own variables. It also gains a refused joint simulation whose variable keeps a shader. `test/lambda/scene3d/simulation.ls` adds seven package cases.

### Simulation samplers — SH13 (built 2026-12-08)

SH5 kept samplers out of simulation uniforms, so static per-record data could only enter as `initial` records copied through every step. For Kelp's 21,988 rest records that would mean 792,000 numbers in the DOM, re-parsed and re-hashed on each projection.

- `scene3d_simulation` resolves its uniforms with samplers allowed under the simulation name space (`scene3d_shader_uniforms(..., samplers=true, ..., names=1)`). A texture is leased for the projection, as an effect's is, because simulation uniforms are rebuilt by every projection; another simulation's variable is bound at its latest records by `scene3d_bind_uniforms`.
- A simulation is registered for the projection only after its uniforms parse, so it cannot find itself ("shader uniform names no simulation variable"), and it finds only simulations declared earlier, which also step earlier in each frame.
- Pictures are now found before simulations (`scene3d_find_pictures` moved ahead of `scene3d_build_simulations`), so a simulation naming one is refused as such: pictures draw with the view, after the simulations have stepped.
- Package: `check_simulation(n, by_id)` checks samplers through `check_sampler`, refusing pictures and self-references (`check_simulation_sampler`).
- Tests: the simulation view case gains `follow`, which samples `fall.position` and the green of `quadrants.png` (exercising the bottom-first row order) and must ride 0.5 above `fall`. It also gains two refusals, a self-reference and a picture. `test/lambda/scene3d/simulation.ls` adds three cases.

### Step time — SH14 (built 2026-12-08)

SH5 steps a simulation several times in one frame when the frame time passes several timesteps, and every step reads the frame's uniforms. A shader that reads a time-varying field (Kelp's current) at the frame's `time` would see the same field in each of those steps.

- `scene3d_simulation_pass` sets the host uniform `step_time` to `clock + timestep`, the time the step reaches, beside `resolution` and `delta`; both program prefixes declare it.
- `step_time` joins the reserved simulation names (`simulation_names`, the package's `SIMULATION_RESERVED`), so no variable or uniform may take it.
- Tests: the `fall` joint shader writes `step_time` as its velocity, so its positions after four and eight steps (stepped in one frame by a seek) match only if each step reads its own time. `test/lambda/scene3d/simulation.ls` refuses a variable named `step_time`.

### Coupled simulations — SH15 (built 2026-12-09)

SH13 let a simulation sample only simulations declared before it, and each simulation took all of a frame's steps before the next began. Kelp's water physics (water-simulation.js) runs four kernels per step, binning the fish, bending the blades against them, then swimming the fish against the blades' reactions, and each reads the others' records as of the start of the step. One-way samplers in declaration order cannot express that loop.

- `scene3d_build_simulations` makes two passes. `scene3d_simulation_declare` parses a simulation's structure, finds or makes it and registers it for the projection; `scene3d_simulation_bind` then resolves its uniforms, so `scene3d_simulation_find` sees every simulation of the projection. A sampler naming the simulation's own variable is refused explicitly ("shader uniform names no simulation variable"), since it reads those through its variables' names.
- `scene3d_simulations_advance` restarts and reads `time` per simulation as before, then repeatedly runs the due step that ends first (`clock + timestep`), ties within a microsecond going to the earlier declared simulation, until none is due or each has used its 240 steps. Sampler bindings already read a variable's `state[current]` at draw time, so each pass sees the others as of that moment. With one step per frame and one timestep this is the old declaration order.
- `SCENE_SIMULATION_LIMIT` rises from 4 to 8 (Kelp declares five: the swimmer, the fish cell lists, the fish contacts, the blades and the fish).
- Tests: `CoupledSimulationsSampleLaterOnesAndStepInTimeOrder` (`test/scene3d/simulation-coupled.ls`): `pace` (1/4 s) samples `tick` (1/8 s), declared after it; a one-second seek must leave `pace` at seven of `tick`'s eight steps, which holds only if the steps interleave in time order with ties to `pace`. `test/lambda/scene3d/simulation.ls` validates two simulations sampling each other.

### Postprocessing targets — SH16 (built 2026-12-09)

Kelp's water composite reads two intermediate images that the chain cannot hold today: the camera-scattering pyramid (camera-scattering.js: nine render targets from ½ to 1/32 of the raster, one with mips) and the epipolar shaft table (a fixed 1024 × 512 RGBA16F target). The two half targets of the main chain are half-size only, and an effect writing one cannot choose its size or mips.

- `<target id resolution-scale? width? height? mipmaps?>` children of `<postprocessing>` (`scene3d_find_post_targets`, before simulations, materials and effects resolve samplers). The size is `floor(resolution-scale × raster)`, at least one texel (default scale 1, at most 1), or a fixed integer `width` × `height` from 1 to 4096; `resolution-scale` and a fixed size are exclusive. The ID has no dot and differs from every picture's. The option is `resolution-scale`, not `scale`, because the validator reads `scale` on every node as a transform. At most 16 targets (`SCENE_POST_TARGET_LIMIT`).
- A linear shader effect with `output: '<target>'` draws into that target instead of the chain color (`Scene3dEffect.output`), at the target's size (`resolution` is the target's), keeping the shader's alpha. The chain color passes on unchanged. A target with mips has them rebuilt after the write (`native_gl_float_target_mipmaps`). `output` is the effect's attribute name because `target` is likewise a transform key.
- An effect samples a target by naming its ID in its uniforms (`Scene3dShaderUniform.post_target`, bound as a float texture). Each target has exactly one writer, and only effects after the writer sample it, so an effect cannot read its own output. `output` excludes `half-target` and `history-input`. Shader materials and simulations cannot sample a target: the chain runs after every scene pass.
- `scene3d_post_targets_prepare` keeps one RGBA16F texture per target in `Scene3dEntry.post_target_textures`, reused while its size and mip flag are unchanged, released when the target goes and reset on context loss.
- `SCENE_EFFECT_LIMIT` rises from 8 to 16 (Kelp's composite needs about a dozen passes).
- Package: `post.target(id, options)` and the `output` option of `post.shader`. The validator mirrors the engine (`check_post_target`, `sampled_targets`, `written_before`, and `check_sampler(…, post)`).
- Tests: `PostTargetsAreWrittenOnceAndSampledByLaterEffects` (`test/scene3d/post-targets.ls`) writes a half-size mipmapped target and a fixed 4 × 2 target, reads both from a later effect (split, its 1 × 1 mip level and a size flag), checks the chain color passes through, recovers from context loss and refuses six scenes. `test/lambda/scene3d/postprocessing.ls` covers the package rules.
- RI-322 was fixed alongside: service prepares now log the diagnostic their owners write.

### Target options — SH17 (built 2026-12-10)

Kelp's source renders its scene pass with `samples: 0` (post-processing.js): the water composite reads one depth per pixel, and FXAA at the end of the chain antialiases. Its caustic targets have no depth buffer. Radiant always rendered a scene at 4× MSAA and gave every picture a depth buffer. At 1280 × 800 Kelp needed about 513 MiB of GL memory, against the 512 MiB budget. Also, under MSAA the composite applied one depth to a pixel that a far blade only half covers, which darkened it.

- `antialias` on `<scene>` (default true) chooses 4× (`Scene3dProjection.antialias`, parsed with the other scene flags). False renders the HDR and output targets with one sample (`Scene3dEntry.target_samples`), and the targets are rebuilt when it changes. A one-sample target is stored as plain textures (RI-323): its color and depth are `GL_TEXTURE_2D`, and a postprocessing effect with `depth-input` declares `uniform sampler2D scene_depth` there (the shader validation expects `GL_SAMPLER_2D` instead of `GL_SAMPLER_2D_MULTISAMPLE`). `texelFetch(scene_depth, pixel, 0)` reads either. The output program and the history depth copy each keep one program per sample layout.
- `'depth-buffer'` on `<picture>` (default true): false allocates the picture's float target without depth (`Scene3dPicture.depth_buffer`), so its draws never depth-test. The target is rebuilt when the flag changes.
- The output stage's carry-back of the chain's change to each coverage sample now scales samples for a darkening change and adds a brightening one (RI-324). Either way the pixel's mean equals the chain's result.
- `native_gl_target()` reads back the framebuffer's stored sample count and charges it (`native_gl_recharge`, shared with WebGL's resize accounting).
- Package: the validator checks `antialias` on scenes and `depth-buffer` on pictures as booleans.
- Tests: `OneSampleScenesKeepHardEdgesAndReplacingChainsLeaveNoSilhouette` (`test/scene3d/target-options.ls`). A one-sample sphere has no partially covered pixel and a 4× one has some; a black chain leaves no silhouette pixel in either; a `sampler2D` depth read works and survives context loss; a picture without depth draws its content; a multisample depth declaration in a one-sample scene is refused. `test/lambda/scene3d/antialias.ls` covers the package rules.

### After-view pictures — SH18 (built 2026-12-11)

Kelp's marine snow (marine-snow.js) is a `Sprite` of 16,000 instances in its own scene, drawn by its own pass (`samples: 0`, no depth buffer) after the water composite and added to the water's result before grading. Each speck reads the scene pass's depth at its pixel and hides behind the nearest surface. Drawn in the view instead, the snow would become the background that the water composite attenuates. A picture could not hold it: pictures drew before the view, at a fixed size, and their content could not read the view's depth.

- `'resolution-scale'` on `<picture>` sizes it to `floor(scale × raster)`, at least one texel, in place of `width` and `height` (`scene3d_target_size`, shared with SH16 targets; a picture must state one or the other). `scene3d_picture_prepare` takes the raster and rebuilds the target when the size changes (`scene3d_target_extent`, shared with `scene3d_post_targets_prepare`); `scene3d_draw_pictures` takes the size from the retained target.
- `'after-view'` on `<picture>` (default false, `Scene3dPicture.after_view`). `scene3d_draw_pictures(entry, pass, after_view, depth, …)` runs twice per frame: before the view for the other pictures, and for these after the opaque, transmissive and linear transparent draws, before `scene3d_post_linear`. Effects sample them in the same frame. Content drawn earlier that samples one reads its previous frame, as with an earlier picture under SH8.
- `'depth-input'` on a shader material (`Scene3dShader.depth_input`): its draws bind the HDR target's depth as `scene_depth` (`NATIVE_GL_BIND_DEPTH_MULTISAMPLE`, multisampled or plain by the target's samples, SH17) and set `scene_depth_size` (the raster) from the pass (`Scene3dPass.depth`, `depth_size`). `scene3d_shader_validate(…, depth_host)` checks the two declared types as it does for effects; the names are host-owned. `scene3d_mesh` refuses the material on any drawable outside an after-view picture, because the view's depth is complete, and not being drawn, only then. Such content also makes the HDR target keep a sampled depth.
- Package: `picture(id, null, null, children, {'resolution-scale': s, 'after-view': true})`; `check_picture` (`texels`, `raster_share`), `check_shader` and `check_depth_inputs` mirror the engine.
- Tests: `AfterViewPicturesReadTheViewDepthAndFollowTheRaster` (`test/scene3d/after-view.ls`). A plane in a raster-sized after-view picture shows where nothing in the view is nearer and hides behind a near wall, in a one-sample scene (`sampler2D`) and a 4× one (`sampler2DMS`), and again after context loss. A half-scale picture has half the raster's size. A forward transparent draw still follows an after-view picture in a scene without a chain. Four scenes are refused (depth input in the view, in a picture drawn before it, a multisampled sampler in a one-sample scene, a picture sized both ways). `test/lambda/scene3d/after-view.ls` covers the package rules.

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
