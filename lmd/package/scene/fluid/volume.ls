// Adapted from Jamie Portsmouth’s Trinity, revision e7f89df4. See LICENSE.

pub let RENDER="
uniform mat4 scene_inv_projection, scene_camera_world;
uniform vec2 scene_depth_size;
uniform vec4 opticalMedium;
uniform vec3 opticalDomain;
#define extinctionScale opticalMedium.x
#define emissionScale opticalMedium.y
#define anisotropy opticalMedium.z
#define sunPower opticalMedium.w
#define fluidScale opticalDomain.x
#define colliderRoughness opticalDomain.y
#define marchSteps opticalDomain.z
uniform vec3 fluidOrigin, sunColor, sunDir, colliderDiffuse, colliderSpec;
uniform sampler2D absorption_sampler, scattering_sampler, Tair_sampler;
const vec3 volMin=vec3(0);
vec3 volMax;
#define Nraymarch int(marchSteps)
vec3 worldAt(vec2 uv,float z) {
    vec4 v=scene_inv_projection*vec4(uv*2.0-1.0,z,1);
    return (scene_camera_world*vec4(v.xyz/v.w,1)).xyz;
}
#define sort2(a,b) { vec3 tmp=min(a,b); b=a+b-tmp; a=tmp; }
#define DENOM_EPSILON 1.0e-7

/// GLSL floating point pseudorandom number generator, from
/// \"Implementing a Photorealistic Rendering System using GLSL\", Toshiya Hachisuka
/// http://arxiv.org/pdf/1505.06022.pdf
float rand(inout vec4 rnd)
{
    const vec4 q = vec4(   1225.0,    1585.0,    2457.0,    2098.0);
    const vec4 r = vec4(   1112.0,     367.0,      92.0,     265.0);
    const vec4 a = vec4(   3423.0,    2646.0,    1707.0,    1999.0);
    const vec4 m = vec4(4194287.0, 4194277.0, 4194191.0, 4194167.0);
    vec4 beta = floor(rnd/q);
    vec4 p = a*(rnd - beta*q) - beta*r;
    beta = (1.0 - sign(p))*0.5*m;
    rnd = p + beta;
    return fract(dot(rnd/m, vec4(1.0, -1.0, 1.0, -1.0)));
}

bool boundsIntersect( in vec3 rayPos, in vec3 rayDir, in vec3 bbMin, in vec3 bbMax,
                      inout float t0, inout float t1 )
{
    vec3 dX = vec3(1.0f/rayDir.x, 1.0f/rayDir.y, 1.0f/rayDir.z);
    vec3 lo = (bbMin - rayPos) * dX;
    vec3 hi = (bbMax - rayPos) * dX;
    sort2(lo, hi);
    bool hit = !( lo.x>hi.y || lo.y>hi.x || lo.x>hi.z || lo.z>hi.x || lo.y>hi.z || lo.z>hi.y );
    t0 = max(max(lo.x, lo.y), lo.z);
    t1 = min(min(hi.x, hi.y), hi.z);
    return hit;
}

float shadowHit(in vec3 rayPos, in vec3 rayDir, in vec3 bbMin, in vec3 bbMax)
{
    // (get first hit assuming rayPos is interior to the AABB)
    vec3 dX = vec3(1.0f/rayDir.x, 1.0f/rayDir.y, 1.0f/rayDir.z);
    vec3 lo = (bbMin - rayPos) * dX;
    vec3 hi = (bbMax - rayPos) * dX;
    sort2(lo, hi);
    return min(min(hi.x, hi.y), hi.z);
}

vec3 sun_transmittance(in vec3 pW, float stepSize, vec4 rnd)
{
    vec3 Tr = vec3(1.0); // transmittance
    float t = shadowHit(pW, sunDir, volMin, volMax);
    float xi = rand(rnd);
    int numSteps = int(ceil(t/stepSize+xi));
    for (int n=0; n<256; ++n)
    {
        if (n>=numSteps) break;
        float dt;
        float tmid;
        if (numSteps==1)
        {
            dt = t;
            tmid = dt*xi;
        }
        else
        {
            float tmin = (float(n) - xi)*stepSize;
            float tmax = min(tmin + stepSize, t);
            tmin = max(0.0, tmin);
            dt = tmax - tmin;
            tmid = 0.5*(tmin+tmax);
        }
        vec3 pMarch = pW + tmid*sunDir;
        vec3 wsP = pMarch - volMin; // transform pMarch into simulation domain:
        vec3 absorption = interp(absorption_sampler, clampToBounds(wsP)).rgb;
        vec3 scattering = interp(scattering_sampler, clampToBounds(wsP)).rgb;
        vec3 sigma_t = (absorption + scattering) * extinctionScale;
        Tr *= exp(-sigma_t*dt); // transmittance over step
    }
    return Tr;
}

float _sdBox(vec3 pW, vec3 bmin, vec3 bmax)
{
    vec3 d = abs(pW-0.5*(bmin+bmax)) - 0.5*(bmax-bmin);
    return min(max(d.x,max(d.y,d.z)),0.0) + length(max(d,0.0));
}

float _collisionSDF(vec3 wsP)
{
    float s = _sdBox(wsP, volMin, volMax);
    return max(s, collisionSDF(wsP, time, L, dL));
}

bool traceSDF(in vec3 start, in vec3 dir, float tend, float lengthScale, inout float t)
{
    float minMarch = 1.0e-3 * lengthScale;
    const float HUGE_VAL = 1.0e20;
    vec3 pW = start;
    vec3 wsP = pW - volMin;
    float sdf = _collisionSDF(wsP);
    float InitialSign = sign(sdf);
    t = InitialSign * sdf;
    if (t>=tend) return false;
    for (int n=0; n<256; n++)
    {
        vec3 pW = start + t*dir;
        wsP = pW - volMin;
        sdf = abs(_collisionSDF(wsP));
        if (sdf<minMarch)
            return true;
        t += InitialSign * sdf;
        if (t>=tend) return false;
    }
    return false;
}

vec3 normalSDF(in vec3 pW, float lengthScale)
{
    // Compute normal as gradient of SDF
    float normalEpsilon = 2.0e-3 * lengthScale;
    vec3 e = vec3(normalEpsilon, 0.0, 0.0);
    vec3 Xp = pW+e.xyy; vec3 Xn = pW-e.xyy;
    vec3 Yp = pW+e.yxy; vec3 Yn = pW-e.yxy;
    vec3 Zp = pW+e.yyx; vec3 Zn = pW-e.yyx;
    vec3 N;
    N = vec3(   _collisionSDF(Xp) - _collisionSDF(Xn),
                _collisionSDF(Yp) - _collisionSDF(Yn),
                _collisionSDF(Zp) - _collisionSDF(Zn));
    return normalize(N);
}


vec3 colliderRadiance(in vec3 pW, in vec3 rayDir, float lengthScale, float stepSize, inout vec4 rnd)
{
    vec3 N = normalSDF(pW, lengthScale); // local SDF normal
    vec3 L = sunDir;
    float LN = max(0.0, dot(L, N));
    vec3 Li = sunPower * sunColor * sun_transmittance(pW, 3.0*stepSize, rnd); // sun radiance
    vec3 R = -reflect(L, N);
    vec3 V = -rayDir;
    vec3 phong = colliderDiffuse*LN + colliderSpec*pow(max(0.0, dot(R, V)), 1.0/colliderRoughness);
    vec3 ambient = 0.05*colliderDiffuse;
    return (phong*Li + ambient);
}

uniform float opticalSeed;
#ifndef FLUID_LIVE_SAMPLES
uniform float scene_sample_index;
uniform sampler2D scene_history;
#endif
vec3 integrate(vec3 rayPos,vec3 rayDir,float maxDist,vec3 Lbackground,inout vec4 rnd) {
    vec3 L=vec3(0), Tr=vec3(1);
    float xi=rand(rnd);
    float lengthScale = length(volMax - volMin);
    float stepSize = lengthScale / float(Nraymarch);

    // intersect ray with volume bounds
    float t0, t1;
    if ( boundsIntersect(rayPos, rayDir, volMin, volMax, t0, t1) )
    {
        t0 = max(0.0, t0);
        t1=min(t1,maxDist);
        if(t1<=t0)return Lbackground;
        float t01 = t1 - t0;

        // Check for hit with collision object
        vec3 trace_start = rayPos + t0*rayDir;
        float t_trace;
        if (traceSDF(trace_start, rayDir, t01, lengthScale, t_trace))
        {
            vec3 hit = trace_start + t_trace*rayDir;
            Lbackground = colliderRadiance(hit, rayDir, lengthScale, stepSize, rnd);
            t1 = t0 + t_trace;
            t01 = t1 - t0;
        }

        int numSteps = int(ceil(t01/stepSize+xi));
        numSteps = min(256, numSteps);
        for (int n=0; n<1024; ++n)
        {
            if (n>=numSteps) break;

            // Compute step bounds
            float dt;
            float tmid;
            if (numSteps==1)
            {
                dt = t01;
                tmid = t0 + dt*xi;
            }
            else
            {
                float tmin = t0 + (float(n) - xi)*stepSize;
                float tmax = min(tmin + stepSize, t1);
                tmin = max(t0, tmin);
                dt = tmax - tmin;
                tmid = 0.5*(tmin+tmax);
            }

            // transform pMarch into simulation domain:
            vec3 pMarch = rayPos + tmid*rayDir;
            vec3 wsP = pMarch - volMin;

            // Compute extinction and albedo at step midpoint
            vec3 absorption = interp(absorption_sampler, clampToBounds(wsP)).rgb;
            vec3 scattering = interp(scattering_sampler, clampToBounds(wsP)).rgb;
            vec3 mediumExtinction = (absorption + scattering);
            vec3 mediumAlbedo = scattering / max(mediumExtinction, vec3(DENOM_EPSILON));
            mediumRemap(mediumExtinction, mediumAlbedo);
            mediumExtinction *= extinctionScale;

            // Compute in-scattered sunlight
            vec3 Li = sunPower * sunColor * sun_transmittance(pMarch, 3.0*stepSize, rnd);
            vec3 dTr = exp(-mediumExtinction*dt); // transmittance over step
            vec3 J = Li * mediumAlbedo * Tr * (vec3(1.0) - dTr); // scattering term integrated over step, assuming constant Li
            L += J * phaseFunction(dot(sunDir, rayDir), anisotropy);

            // Emit radiation from hot air
            vec4 T = interp(Tair_sampler, clampToBounds(wsP));
            vec3 emission = emissionScale * temperatureToEmission(T);
            L += Tr * emission * dt;

            // Update transmittance for start of next step
            Tr *= dTr;
        }
    }

    // Add background \"sky\" radiance, attenuated by volume
    L += Tr * Lbackground;

    return L;
}
void main() {
    vec2 uv=gl_FragCoord.xy/resolution;
    float z=texelFetch(scene_depth,clamp(ivec2(uv*scene_depth_size),ivec2(0),ivec2(scene_depth_size)-1),0).r;
    vec3 nearPoint=worldAt(uv,-1.0);
    vec3 rayDir=normalize(worldAt(uv,0.0)-nearPoint);
    vec3 rayPos=(nearPoint-fluidOrigin)/fluidScale;
    float maxDist=z>=1.0 ? 1e20 : max(0.0,dot(worldAt(uv,z*2.0-1.0)-nearPoint,rayDir)/fluidScale);
    fluidTime();
    time=texelFetch(fluidClock,ivec2(0),0).x*timestep;
    init();
    volMax=fluidGrid.xyz;
    vec3 background=texture(color_input,uv).rgb;
    vec4 tick=texelFetch(fluidClock,ivec2(0),0);
    if (tick.x==0.0) {fragment_color=vec4(background,1);return;}
    // Each pixel reuses its sequence after a camera or field edit.
    uvec2 p=uvec2(gl_FragCoord.xy);
    uint key=p.x*747796405u+p.y*2891336453u+uint(opticalSeed);
    vec4 rnd;
    for(int i=0;i<4;i++) {
        key=1664525u*key+1013904223u;
        rnd[i]=1.0+float(key % 4194000u);
    }
#ifdef FLUID_LIVE_SAMPLES
    vec3 mean=vec3(0);
    for(int i=0;i<FLUID_LIVE_SAMPLES;i++)
        mean+=(integrate(rayPos,rayDir,maxDist,background,rnd)-mean)/float(i+1);
#else
    int index=int(scene_sample_index);
    // Trinity advances its stored RNG once per volume sample. Recover the same point in the sequence.
    for(int i=0;i<index;i++) rand(rnd);
    vec3 sampleColor=integrate(rayPos,rayDir,maxDist,background,rnd);
    vec3 mean=sampleColor;
    if(index>0) {
        vec3 previous=texelFetch(scene_history,ivec2(gl_FragCoord.xy),0).rgb;
        mean=previous+(sampleColor-previous)/float(index+1);
    }
#endif
    fragment_color=vec4(mean,1);
}
"

// Return linear color so the scene transfer presents the graded display values.
pub let DISPLAY="
uniform float exposure, invGamma, saturation;
void main() {
    vec3 c=texture(color_input,gl_FragCoord.xy/resolution).rgb;
    c=pow(max(c,vec3(0)),vec3(invGamma))*exp2(exposure);
    c=c/(vec3(1)+c);
    float mean=(c.r+c.g+c.b)/3.0;
    vec3 d=c-vec3(mean);
    c=clamp(vec3(mean)+sign(d)*pow(abs(d),vec3(1.0/saturation)),0.0,1.0);
    fragment_color=vec4(mix(c/12.92,pow((c+0.055)/1.055,vec3(2.4)),step(vec3(0.04045),c)),1);
}
"
