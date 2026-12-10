// Retained GPU volumes using the programmable Trinity solver and optical model.
import s: lambda.scene
import post: lambda.scene.postprocessing
import k: .fluid.solver
import volume: .fluid.volume
import dom
import radiant
import math

pub fn load(source) any^ => input(source,'json')^

pub let presets=[
    "basic-plume", "dust-devil", "dust-devil-ii", "dust-devil-iii",
    "dye-collision", "dye-collision-ii", "ink-mix", "ink-mix-ii",
    "moving-fireball", "moving-fireball-ii", "moving-fireball-iii", "nuke",
    "nuke-ii", "nuke-iii", "plume-sphere-collider-i", "plume-sphere-collider-ii",
    "plume-walls", "vortex-street", "vortex-street-ii", "vortex-street-iii",
    "vortex-street-iv"
]
pub fn preset(name:string) map^ {
    if (not contains(presets,name)^) {raise error("fluid: unknown Trinity preset: "++name)}
    return load(sys.lambda.home++"/package/scene/fluid/presets/"++name++".json")^
}

fn stage_id(id, stage) => id ++ "-" ++ stage
fn field(id, stage, variable) => stage_id(id,stage) ++ "." ++ variable
fn single(id,dims,variable,shader,uniforms,format="rgba32f",scratch=false) element^ =>
    s.simulation(id,dims[0],dims[1],[<variable name:variable,shader:shader,format:format>],uniforms,
        {manual:true,'field-grid':true,scratch:scratch})
fn medium(id,dims,shader,uniforms) element^ =>
    s.simulation(id,dims[0],dims[1],[for (name in ["motion","heat","absorb","scatter"]) s.variable(name,null)],
        uniforms,{manual:true,'field-grid':true,'linear-filter':true,scratch:true,shader:shader})
fn inputs(id, motion_stage, medium_stage) => {
    Vair_sampler:field(id,motion_stage,"motion"),Tair_sampler:field(id,medium_stage,"heat"),
    absorption_sampler:field(id,medium_stage,"absorb"),scattering_sampler:field(id,medium_stage,"scatter")
}
let CLOCK_SHADER="uniform float duration;
void main() {
    vec2 tick=texelFetch(tickState,ivec2(0),0).xy;
    fragment_color=vec4((tick.x>=duration?0.0:tick.x)+1.0,mod(tick.y+1.0,1048576.0),0,0);
}"

// An instance contributes resources and an effect to the caller's scene and linear post chain.
pub fn prepare(preset,options={}) any^ {
    let sol=preset.SOLVER_STATE, render=preset.RENDERER_STATE, hooks=preset.EDITOR_STATE
    let id=options.id or "fluid"
    if (not (id is string) or len(id)^<1 or len(binary(id)^)^>118 or contains(id,".")^) { raise error("fluid: invalid instance id") }
    if (not (sol is map and render is map and hooks is map) or
        not all([for (key in ["common_glsl","initial_glsl","inject_glsl","influence_glsl","collide_glsl","render_glsl"]) hooks[key] is string])^) {
        raise error("fluid: expected a Trinity preset with solver, renderer and six GLSL hooks")
    }
    let grid=options.grid or [sol.Nx,sol.Ny,sol.Nz]
    if (not (grid is array) or len(grid)^!=3 or not all([for (n in grid) n is int and n>=2 and n<=4096])^) {
        raise error("fluid: grid needs three integer extents between 2 and 4096")
    }
    let cols=min(grid[1],4096 div grid[0])^
    let dims=[cols*grid[0],((grid[1]+cols-1) div cols)*grid[2]]
    if (dims[1]>4096) { raise error("fluid: atlas exceeds the 4096-pixel target dimension") }
    let dt=sol.timestep,duration=sol.max_timesteps,relax=sol.NprojSteps
    if (not (dt is number and dt>0 and duration is number and duration>=1 and relax is number and relax>=0)) {
        raise error("fluid: invalid solver timing or projection iterations")
    }
    if (not (render.spp_per_frame is number and render.spp_per_frame>=1 and render.spp_per_frame<=8 and render.max_spp is number and
        render.max_spp<=1024 and render.max_spp>=render.spp_per_frame and render.Nraymarch is number and render.Nraymarch>=1)) {
        raise error("fluid: invalid renderer sample count or raymarch resolution")
    }
    let origin=options.origin or [0,0,0]
    if (not (origin is array) or len(origin)^!=3 or not all([for (v in origin) v is number])^) {
        raise error("fluid: origin needs three coordinates")
    }
    let scale=if (options.scale==null) 1.0 else options.scale
    if (not (scale is number) or scale<=0) {raise error("fluid: scale must be positive")}
    let clock=field(id,"clock","tickState"),shape=[*grid,cols]
    let common={*:preset.SIMULATION_STATE,*:(options.uniforms or {}),time:0.0,fluidGrid:shape,fluidClock:clock,fluidTiming:[dt,duration]}
    let base=k.GRID ++ k.TIME ++ hooks.common_glsl ++ "\n" ++ hooks.collide_glsl ++ "\n"
    let before=inputs(id,"correct","advect"),injected=inputs(id,"inject","inject")
    let adv=field(id,"advect","motion"),curl=field(id,"curl","curlField"),pressure=field(id,"pressure","relax")
    let nodes=[
        single(stage_id(id,"clock"),[1,1],"tickState",CLOCK_SHADER,{time:0,duration:duration}),
        medium(stage_id(id,"inject"),dims,base ++ hooks.initial_glsl ++ "\n" ++ hooks.inject_glsl ++ "\n" ++ k.SOLID ++ k.INJECT,
            {*:common,*:before}),
        single(stage_id(id,"curl"),dims,"curlField",k.GRID ++ k.CURL,
            {time:0,fluidGrid:shape,Vair_sampler:injected.Vair_sampler},"rgba32f",true),
        medium(stage_id(id,"advect"),dims,base ++ hooks.influence_glsl ++ "\n" ++ k.INTERP ++ k.SOLID ++ k.ADVECT,
            {*:common,*:injected,vorticity_sampler:curl,vorticity_scale:sol.vorticity_scale}),
        single(stage_id(id,"div"),dims,"divergence",base ++ k.SOLID ++ k.DIV,{*:common,Vair_sampler:adv},"r32f",true),
        single(stage_id(id,"pressure"),dims,"relax",base ++ k.SOLID ++ k.PROJECT,
            {*:common,advected:adv,Tair_sampler:before.Tair_sampler,divVair_sampler:field(id,"div","divergence"),expansion:sol.expansion*0.01},"rg32f"),
        single(stage_id(id,"correct"),dims,"motion",base ++ k.SOLID ++ k.UPDATE,{*:common,Vair_sampler:adv,relaxed:pressure},"rgba32f",true)
    ]
    let lat=render.sunLatitude*math.pi/180.0,lon=render.sunLongitude*math.pi/180.0
    let optic={*:common,opticalSeed:if (options.seed==null) 1 else options.seed,absorption_sampler:before.absorption_sampler,scattering_sampler:before.scattering_sampler,
        Tair_sampler:before.Tair_sampler,fluidOrigin:origin,
        sunColor:render.sunColor,opticalDomain:[scale,render.colliderRoughness,render.Nraymarch],
        sunDir:[math.cos(lat)*math.cos(lon),math.sin(lat),math.cos(lat)*math.sin(lon)],
        opticalMedium:[10.0**render.extinctionScale,10.0**render.emissionScale,render.anisotropy,10.0**render.sunPower],
        colliderDiffuse:render.colliderDiffuse,colliderSpec:render.colliderSpec}
    let depth=if (options.antialias==false) "uniform sampler2D scene_depth;\n" else "uniform sampler2DMS scene_depth;\n"
    let sequence=options.refinement!=false
    let live=int(render.spp_per_frame)^
    let sampling=if (sequence) {'history-input':true,'sample-sequence':true,'data-samples':live} else {}
    let mode=if (sequence) "" else "#define FLUID_LIVE_SAMPLES "++string(live)^++"\n"
    let effect=post.shader(mode ++ base ++ hooks.render_glsl ++ "\n" ++ k.INTERP ++ depth ++ volume.RENDER,optic,
        {id:stage_id(id,"volume"),'depth-input':true,'background-input':true,*:sampling})
    return {id:id,refinement:sequence,interactive_samples:live,max_samples:int(render.max_spp)^,nodes:nodes,effect:effect,grid:grid,atlas:dims,columns:cols,iterations:2*int(floor(relax)^)^,
        before:[stage_id(id,"inject"),*(if (sol.vorticity_scale>0) [stage_id(id,"curl")] else []),
            stage_id(id,"advect"),stage_id(id,"div")],pressure:stage_id(id,"pressure"),
        after:[stage_id(id,"correct"),stage_id(id,"clock")],fields:before,field_bytes:180*dims[0]*dims[1]+32}
}

// All stages draw their complete field. The command's active-record count applies to scatter and active-row stages.
pn dispatch(node,passes,repetitions:int) {
    let ok=radiant.scene(node,{operation:"simulation_steps",passes:passes,steps:repetitions,count:1})^
    if (ok!=true) {raise error("fluid: GPU pass rejected: " ++ join(passes,",")^)}
}
pn set_samples(node,instance,samples:int,required:bool=false) {
    if (not instance.refinement) {return}
    let effect=dom.get_element_by_id(node,stage_id(instance.id,"volume"))
    if (effect==null) {
        if (required) {raise error("fluid: volume effect is not mounted")}
        return
    }
    let value=string(samples)^
    if (dom.get_attribute(effect,"data-samples")!=value) {dom.set_attribute(effect,"data-samples",value)}
}
pub pn step(node,instance,ticks:int=1) {
    if (ticks<0) { raise error("fluid: negative tick count") }
    if (ticks>0) {set_samples(node,instance,instance.interactive_samples)^}
    var done=0
    while (done<ticks) {
        dispatch(node,instance.before,1)^
        var left=int(instance.iterations)^
        while (left>0) {
            let count=int(min(240,left)^)^
            dispatch(node,[instance.pressure],count)^
            left=left-count
        }
        dispatch(node,instance.after,1)^
        done=done+1
    }
    return done
}

// Explicit still-image and reset commands read and update the four-float clock.
pn edit_clock(node,instance,restart:bool,samples:int) {
    let id=stage_id(instance.id,"clock")
    let clock=radiant.scene(node,{operation:"simulation_read",id:id,field:"tickState",first:0,count:1})^
    if (not (clock is array)) {raise error("fluid: cannot read the fluid clock")}
    var data:f32[]=fill(4,0.0f32)^
    data[0]=if (restart) 0.0f32 else f32(clock[0])^
    data[1]=f32(if (restart) (int(clock[1])^+1)%1048576 else clock[1])^
    data[2]=f32(samples)^
    let ok=radiant.scene(node,{operation:"simulation_write",id:id,field:"tickState",first:0,count:1,values:data})^
    if (ok!=true) {raise error("fluid: cannot update the fluid clock")}
    return true
}

pub pn reset(node,instance) {
    set_samples(node,instance,instance.interactive_samples)^
    return edit_clock(node,instance,true,0)^
}

// Recompute the seeded estimate against the current scene depth and radiance.
pub pn refine(node,instance,samples:int) {
    if (not instance.refinement) {raise error("fluid: prepare with refinement enabled for still sampling")}
    if (samples<1 or samples>instance.max_samples) {raise error("fluid: sample count outside preset limits")}
    set_samples(node,instance,samples,true)^
    return edit_clock(node,instance,false,samples)^
}

// Trinity grades HDR radiance before the scene encodes its final sRGB pixels.
pub fn display(preset) element^ {
    let r=preset.RENDERER_STATE
    return post.shader(volume.DISPLAY,{exposure:r.exposure,invGamma:1.0/r.gamma,saturation:r.saturation})
}
