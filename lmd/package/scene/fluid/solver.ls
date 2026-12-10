// Adapted from Jamie Portsmouth’s Trinity, revision e7f89df4. See LICENSE.

pub let GRID="
uniform vec4 fluidGrid;
#define Nx int(fluidGrid.x)
#define Ny int(fluidGrid.y)
#define Nz int(fluidGrid.z)
#define Ncol int(fluidGrid.w)
vec3 L;
const float dL=1.0;
vec3 mapFragToVs(ivec2 frag) {
    return vec3(frag.x % Nx, frag.x / Nx + (frag.y / Nz) * Ncol, frag.y % Nz) + 0.5;
}
ivec2 mapVsToFrag(ivec3 p) {
    return ivec2((p.y % Ncol)*Nx+p.x, (p.y/Ncol)*Nz+p.z);
}
"

pub let TIME="
uniform sampler2D fluidClock;
uniform vec2 fluidTiming;
float timestep, time, frame, serial;
void fluidTime() {
    vec2 tick=texelFetch(fluidClock,ivec2(0),0).xy;
    frame=tick.x >= fluidTiming.y ? 0.0 : tick.x;
    serial=tick.y;
    timestep=fluidTiming.x;
    time=frame*timestep;
    L=fluidGrid.xyz;
}
"

pub let INTERP="
vec3 clampToBounds(vec3 p) { return clamp(p, vec3(dL), L-vec3(dL)); }
// XZ is linearly filtered inside each atlas tile. Blend the two adjacent Y slices.
vec4 interp(sampler2D field, vec3 wsP) {
    vec3 p=wsP/dL;
    float y=p.y-0.5;
    int lo=clamp(int(floor(y)),0,Ny-1), hi=min(lo+1,Ny-1);
    vec2 size=vec2(textureSize(field,0));
    vec2 uv0=(vec2(mapVsToFrag(ivec3(0,lo,0)))+p.xz)/size;
    vec2 uv1=(vec2(mapVsToFrag(ivec3(0,hi,0)))+p.xz)/size;
    return mix(texture(field,uv0),texture(field,uv1),1.0-(float(hi)-y));
}
"

pub let SOLID="
bool isSolidCell(in ivec3 vsPi)
{
    vec3 vsP = vec3(float(vsPi.x)+0.5, float(vsPi.y)+0.5,float(vsPi.z)+0.5);
    vec3 wsP = vsP*dL;
    return collisionSDF(wsP, time, L, dL) < 0.0;
}
"

pub let INJECT="
uniform sampler2D Vair_sampler, Tair_sampler, absorption_sampler, scattering_sampler;
void main()
{
    fluidTime();
    init();

    // fragment range over [N*N, N] space
    ivec2 frag = ivec2(gl_FragCoord.xy);
    vec3 vsP = mapFragToVs(frag);
    ivec3 vsPi = ivec3(floor(vsP));
    vec3 wsP = vsP*dL;

    vec4 velocityPressure=texelFetch(Vair_sampler,frag,0);
    vec3 v=velocityPressure.xyz;
    vec4 T=texelFetch(Tair_sampler,frag,0);
    vec3 absorption=texelFetch(absorption_sampler,frag,0).rgb;
    vec3 scattering=texelFetch(scattering_sampler,frag,0).rgb;
    if(frame==0.0) {
        vec3 medium=vec3(0), albedo=vec3(0);
        v=vec3(0); T=vec4(0); velocityPressure.w=0.0;
        initial_conditions(wsP,L,dL,v,T,medium,albedo);
        scattering=medium*albedo;
        absorption=medium-scattering;
    }
    if(!isSolidCell(vsPi)) {
        // Inject mass and modify temperature:
        vec3 vInflow      = vec3(0.0);
        vec4 Tinflow      = vec4(0.0);
        vec3 mediumInflow = vec3(0.0);
        vec3 mediumAlbedo = vec3(0.5);

        inject(wsP, time, L, dL,
               v, vInflow,
               T, Tinflow,
               mediumInflow, mediumAlbedo);

        v += vInflow * timestep;
        T += Tinflow * timestep;

        vec3 scatteringInflow = mediumAlbedo * mediumInflow;
        vec3 absorptionInflow = mediumInflow - scatteringInflow;
        absorption += absorptionInflow * timestep;
        scattering += scatteringInflow * timestep;

    }
    next_motion=vec4(v,velocityPressure.w);
    next_heat=T;
    next_absorb=vec4(absorption,0);
    next_scatter=vec4(scattering,0);
}
"

pub let CURL="
uniform sampler2D Vair_sampler;
vec3 curl_v(in ivec3 vsXi)
{
    int ix = vsXi.x;
    int iy = vsXi.y;
    int iz = vsXi.z;
    ivec3 X_ip = ivec3(min(ix+1, Nx-1), iy, iz);
    ivec3 X_in = ivec3(max(ix-1,    0), iy, iz);
    ivec3 X_jp = ivec3(ix, min(iy+1, Ny-1), iz);
    ivec3 X_jn = ivec3(ix, max(iy-1,    0), iz);
    ivec3 X_kp = ivec3(ix, iy, min(iz+1, Nz-1));
    ivec3 X_kn = ivec3(ix, iy, max(iz-1,    0));

    // Get velocity values on stencil
    vec3 v_xp = texelFetch(Vair_sampler, mapVsToFrag(X_ip), 0).rgb;
    vec3 v_xn = texelFetch(Vair_sampler, mapVsToFrag(X_in), 0).rgb;
    vec3 v_yp = texelFetch(Vair_sampler, mapVsToFrag(X_jp), 0).rgb;
    vec3 v_yn = texelFetch(Vair_sampler, mapVsToFrag(X_jn), 0).rgb;
    vec3 v_zp = texelFetch(Vair_sampler, mapVsToFrag(X_kp), 0).rgb;
    vec3 v_zn = texelFetch(Vair_sampler, mapVsToFrag(X_kn), 0).rgb;

    // Construct components of curl(v)
    float inv2dL = 0.5/dL;
    float dvy_dx = (v_xp.y - v_xn.y) * inv2dL;
    float dvz_dx = (v_xp.z - v_xn.z) * inv2dL;
    float dvx_dy = (v_yp.x - v_yn.x) * inv2dL;
    float dvz_dy = (v_yp.z - v_yn.z) * inv2dL;
    float dvx_dz = (v_zp.x - v_zn.x) * inv2dL;
    float dvy_dz = (v_zp.y - v_zn.y) * inv2dL;
    vec3 curl = vec3(dvz_dy - dvy_dz, dvx_dz - dvz_dx, dvy_dx - dvx_dy);
    return curl;
}
void main()
{
    L=fluidGrid.xyz;
    // Compute vorticity
    ivec2 frag = ivec2(gl_FragCoord.xy);
    ivec3 vsX = ivec3(floor(mapFragToVs(frag)));
    vec3 vorticity = curl_v(vsX);
    fragment_color = vec4(vorticity, 0.0);
}
"

pub let ADVECT="
uniform sampler2D Vair_sampler, Tair_sampler, absorption_sampler, scattering_sampler, vorticity_sampler;
uniform float vorticity_scale;
vec3 back_advect(in vec3 wsP, in vec3 vX, float h)
{
    // RK4 integration for position wsP advected backwards through time h:
    vec3 k1 = vX;
    vec3 k2 = interp(Vair_sampler, clampToBounds(wsP - 0.5*h*k1)).xyz;
    vec3 k3 = interp(Vair_sampler, clampToBounds(wsP - 0.5*h*k2)).xyz;
    vec3 k4 = interp(Vair_sampler, clampToBounds(wsP -     h*k3)).xyz;
    return clampToBounds(wsP - h*(k1 + 2.0*k2 + 2.0*k3 + k4)/6.0);
}
vec3 vorticityConfinementForce(ivec2 frag, in ivec3 vsPi)
{
    int ix = vsPi.x;
    int iy = vsPi.y;
    int iz = vsPi.z;
    ivec3 X_ip = ivec3(min(ix+1, Nx-1), iy, iz);
    ivec3 X_in = ivec3(max(ix-1,    0), iy, iz);
    ivec3 X_jp = ivec3(ix, min(iy+1, Ny-1), iz);
    ivec3 X_jn = ivec3(ix, max(iy-1,    0), iz);
    ivec3 X_kp = ivec3(ix, iy, min(iz+1, Nz-1));
    ivec3 X_kn = ivec3(ix, iy, max(iz-1,    0));

    // Take gradient of vorticity magnitude field
    float omega_xp = length(texelFetch(vorticity_sampler, mapVsToFrag(X_ip), 0).rgb);
    float omega_xn = length(texelFetch(vorticity_sampler, mapVsToFrag(X_in), 0).rgb);
    float omega_yp = length(texelFetch(vorticity_sampler, mapVsToFrag(X_jp), 0).rgb);
    float omega_yn = length(texelFetch(vorticity_sampler, mapVsToFrag(X_jn), 0).rgb);
    float omega_zp = length(texelFetch(vorticity_sampler, mapVsToFrag(X_kp), 0).rgb);
    float omega_zn = length(texelFetch(vorticity_sampler, mapVsToFrag(X_kn), 0).rgb);

    vec3 eta = vec3(omega_xp - omega_xn, omega_yp - omega_yn, omega_zp - omega_zn);
    vec3 N = eta / (length(eta) + 1.0e-6);
    vec3 omega = texelFetch(vorticity_sampler, frag, 0).rgb;
    return vorticity_scale * cross(N, omega);
}
void main()
{
    fluidTime();
    init();

    // fragment range over [N*N, N] space
    ivec2 frag = ivec2(gl_FragCoord.xy);
    vec3 vsP = mapFragToVs(frag);
    ivec3 vsPi = ivec3(floor(vsP));

    if (isSolidCell(vsPi))
    {
        next_motion=texelFetch(Vair_sampler,frag,0);
        next_heat=texelFetch(Tair_sampler,frag,0);
        next_absorb=texelFetch(absorption_sampler,frag,0);
        next_scatter=texelFetch(scattering_sampler,frag,0);
    }
    else
    {
        // Apply semi-Lagrangian advection
        vec3 v0 = texelFetch(Vair_sampler, frag, 0).xyz;
        vec3 wsP = vsP*dL;
        vec3 wsP_back = back_advect(wsP, v0, timestep);
        vec3 v          = interp(Vair_sampler, wsP_back).rgb;
        float P         = interp(Vair_sampler, wsP_back).w;
        vec4 T          = interp(Tair_sampler, wsP_back);
        vec3 absorption = interp(absorption_sampler, wsP_back).rgb;
        vec3 scattering = interp(scattering_sampler, wsP_back).rgb;
        vec3 medium = absorption + scattering;

        // Apply external forces
        v += timestep * externalForces(wsP, time, L, dL, v, P, T, medium);

        // Apply vorticity confinement:
        if (vorticity_scale > 0.0)
            v += timestep * vorticityConfinementForce(frag, vsPi);

        next_motion = vec4(v,P);
        next_heat       = T;
        next_absorb = vec4(absorption, 0.0);
        next_scatter = vec4(scattering, 0.0);
    }
}
"

pub let DIV="
uniform sampler2D Vair_sampler;
void main()
{
    fluidTime();
    init();

    ivec2 frag = ivec2(gl_FragCoord.xy);
    ivec3 vsX = ivec3(floor(mapFragToVs(frag)));
    int ix = vsX.x;
    int iy = vsX.y;
    int iz = vsX.z;

    // Apply Neumann boundary conditions at grid boundaries
    ivec3 X_ip = ivec3(min(ix+1, Nx-1), iy, iz);
    ivec3 X_in = ivec3(max(ix-1,    0), iy, iz);
    ivec3 X_jp = ivec3(ix, min(iy+1, Ny-1), iz);
    ivec3 X_jn = ivec3(ix, max(iy-1,    0), iz);
    ivec3 X_kp = ivec3(ix, iy, min(iz+1, Nz-1));
    ivec3 X_kn = ivec3(ix, iy, max(iz-1,    0));

    float V_xp = texelFetch(Vair_sampler, mapVsToFrag(X_ip), 0).x;
    float V_xn = texelFetch(Vair_sampler, mapVsToFrag(X_in), 0).x;
    float V_yp = texelFetch(Vair_sampler, mapVsToFrag(X_jp), 0).y;
    float V_yn = texelFetch(Vair_sampler, mapVsToFrag(X_jn), 0).y;
    float V_zp = texelFetch(Vair_sampler, mapVsToFrag(X_kp), 0).z;
    float V_zn = texelFetch(Vair_sampler, mapVsToFrag(X_kn), 0).z;

    // Apply solid no-slip boundary conditions
    if (isSolidCell(X_ip)) V_xp = 0.0;
    if (isSolidCell(X_in)) V_xn = 0.0;
    if (isSolidCell(X_jp)) V_yp = 0.0;
    if (isSolidCell(X_jn)) V_yn = 0.0;
    if (isSolidCell(X_kp)) V_zp = 0.0;
    if (isSolidCell(X_kn)) V_zn = 0.0;

    float divVair = 0.5 * ((V_xp - V_xn) + (V_yp - V_yn) + (V_zp - V_zn)) / dL;
    fragment_color = vec4(divVair);
}
"

pub let PROJECT="
uniform sampler2D advected, Tair_sampler, divVair_sampler;
uniform float expansion;
float fluidPressure(ivec2 cell) {
    vec2 prev=texelFetch(relax,cell,0).xy;
    return prev.y==serial+1.0 ? prev.x : texelFetch(advected,cell,0).w;
}
void main()
{
    fluidTime();
    init();

    ivec2 frag = ivec2(gl_FragCoord.xy);
    ivec3 vsX = ivec3(floor(mapFragToVs(frag)));
    int ix = vsX.x;
    int iy = vsX.y;
    int iz = vsX.z;

    // Apply Neumann boundary conditions at grid boundaries
    ivec3 X_ip = ivec3(min(ix+1, Nx-1), iy, iz);
    ivec3 X_in = ivec3(max(ix-1,    0), iy, iz);
    ivec3 X_jp = ivec3(ix, min(iy+1, Ny-1), iz);
    ivec3 X_jn = ivec3(ix, max(iy-1,    0), iz);
    ivec3 X_kp = ivec3(ix, iy, min(iz+1, Nz-1));
    ivec3 X_kn = ivec3(ix, iy, max(iz-1,    0));

    // Get air pressure, temperature and velocity divergence at voxel
    float P     = fluidPressure(frag);
    float T     = texelFetch(Tair_sampler, frag, 0).x;
    float div_v = texelFetch(divVair_sampler, frag, 0).x;

    // Introduce local expansion due to heated fluid
    div_v -= timestep * expansion * T;

    // Get pressure values at local stencil
    float P_xp = fluidPressure(mapVsToFrag(X_ip));
    float P_xn = fluidPressure(mapVsToFrag(X_in));
    float P_yp = fluidPressure(mapVsToFrag(X_jp));
    float P_yn = fluidPressure(mapVsToFrag(X_jn));
    float P_zp = fluidPressure(mapVsToFrag(X_kp));
    float P_zn = fluidPressure(mapVsToFrag(X_kn));

    // Apply pressure Neumann boundary-condition for solid cells:
    if (isSolidCell(X_ip)) P_xp = P;
    if (isSolidCell(X_in)) P_xn = P;
    if (isSolidCell(X_jp)) P_yp = P;
    if (isSolidCell(X_jn)) P_yn = P;
    if (isSolidCell(X_kp)) P_zp = P;
    if (isSolidCell(X_kn)) P_zn = P;

    // Thus compute Jacobi-relaxation solution of Poisson equation:
    //   Laplacian[p] = Divergence[v]
    float avgp = (P_xp + P_xn + P_yp + P_yn + P_zp + P_zn) / 6.0;

    // For the pressure projection formula, see:
    //  - \"Fast Fluid Dynamics Simulation on the GPU\", Harris
    //  - \"Real-Time Simulation and Rendering of 3D Fluids\", Crane et. al
    //  - Numerical Recipes 19.5.5, extended to 3d
    float P_relax = avgp - dL*dL*div_v/6.0;

    fragment_color=vec4(P_relax,serial+1.0,0,0);
}
"

pub let UPDATE="
uniform sampler2D Vair_sampler, relaxed;
float fluidPressure(ivec2 cell) {
    vec2 p=texelFetch(relaxed,cell,0).xy;
    return p.y==serial+1.0 ? p.x : texelFetch(Vair_sampler,cell,0).w;
}
void main()
{
    fluidTime();
    init();

    // Setup local stencil:
    ivec2 frag = ivec2(gl_FragCoord.xy);
    ivec3 vsXi = ivec3(floor(mapFragToVs(frag)));
    int ix = vsXi.x;
    int iy = vsXi.y;
    int iz = vsXi.z;

    // Apply Neumann boundary conditions at grid boundaries
    ivec3 X_ip = ivec3(min(ix+1, Nx-1), iy, iz);
    ivec3 X_in = ivec3(max(ix-1,    0), iy, iz);
    ivec3 X_jp = ivec3(ix, min(iy+1, Ny-1), iz);
    ivec3 X_jn = ivec3(ix, max(iy-1,    0), iz);
    ivec3 X_kp = ivec3(ix, iy, min(iz+1, Nz-1));
    ivec3 X_kn = ivec3(ix, iy, max(iz-1,    0));

    // air velocity at voxel
    vec3 v = texelFetch(Vair_sampler, frag, 0).rgb;

    // Get pressure values at local stencil
    float  P   = fluidPressure(frag);
    float P_xp = fluidPressure(mapVsToFrag(X_ip));
    float P_xn = fluidPressure(mapVsToFrag(X_in));
    float P_yp = fluidPressure(mapVsToFrag(X_jp));
    float P_yn = fluidPressure(mapVsToFrag(X_jn));
    float P_zp = fluidPressure(mapVsToFrag(X_kp));
    float P_zn = fluidPressure(mapVsToFrag(X_kn));

    // Apply pressure Neumann boundary-condition for solid cells:
    vec3 vMask = vec3(1.0, 1.0, 1.0);
    if (isSolidCell(X_ip)) { P_xp = P; vMask.x = 0.0; }
    if (isSolidCell(X_in)) { P_xn = P; vMask.x = 0.0; }
    if (isSolidCell(X_jp)) { P_yp = P; vMask.y = 0.0; }
    if (isSolidCell(X_jn)) { P_yn = P; vMask.y = 0.0; }
    if (isSolidCell(X_kp)) { P_zp = P; vMask.z = 0.0; }
    if (isSolidCell(X_kn)) { P_zn = P; vMask.z = 0.0; }

    // Update air velocity accordingly (see \"Real-Time Simulation and Rendering of 3D Fluids\", Crane et. al)
    vec3 gradp = 0.5*vec3(P_xp - P_xn, P_yp - P_yn, P_zp - P_zn)/dL;
    vec3 vnew = v - gradp;
    vnew = vMask*vnew;

    fragment_color=vec4(vnew,P);
}
"
