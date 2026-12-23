#version 450
#extension GL_GOOGLE_include_directive : require

layout(location = 0) in vec2 vUv;
layout(set = 2, binding = 0) uniform sampler2D scene;
layout(set = 2, binding = 1) uniform sampler2D mask;
layout(set = 2, binding = 2) uniform sampler2D texDepth;
layout(set = 3, binding = 0) uniform FieldUbo
{
    vec4 srcRect;
    vec4 maskRect;
    vec4 params;
    vec4 camera;
};
layout(set = 3, binding = 1) uniform FieldModUbo
{
    vec4 fogParams;
    vec4 tintParams;    // rgb = albedo tint, w = footstep_particles scale
    vec4 reflectParams; // x=strength, y=ripple, z=zone_mask (bit0=water, bit1=wet_floor), w=hdr_active
    vec4 styleParams;   // x=weather_mode, y=color_grade, z=time_variant, w=depth_fog_scale
    vec4 fxScale;       // x=mist, y=scene_detail, z=water_effects, w=ambient_particles
};
layout(location = 0) out vec4 result;

#include "light_surface.glsl"
#include "light_coverage.glsl"
#include "color_space.glsl"
#include "shader_noise.glsl"
#include "depth_normals.glsl"
#include "field_grading_weather.glsl"

void main()
{
    vec2 p = vUv * maskRect.zw;
    vec2 pCell = floor(p) + 0.5;
    ivec2 srcMin = ivec2(srcRect.xy);
    ivec2 srcMax = max(ivec2(srcRect.xy + srcRect.zw) - ivec2(1), srcMin);
    ivec2 fragPx = clamp(ivec2(srcRect.xy + vUv * srcRect.zw), srcMin, srcMax);
    vec2 invSceneSize = 1.0 / max(vec2(textureSize(scene, 0)), vec2(1.0));
    vec2 sceneUv = clamp(srcRect.xy + vUv * srcRect.zw, srcRect.xy + vec2(0.5),
                         srcRect.xy + srcRect.zw - vec2(0.5)) *
                   invSceneSize;
    result = textureLod(scene, sceneUv, 0.0);
    vec4 tag = surface(pCell);
    if (tag.a < 0.1)
        return;

    float aR = surfaceClamped(pCell + vec2( 1.0,  0.0)).a;
    float aL = surfaceClamped(pCell + vec2(-1.0,  0.0)).a;
    float aD = surfaceClamped(pCell + vec2( 0.0,  1.0)).a;
    float aU = surfaceClamped(pCell + vec2( 0.0, -1.0)).a;
    float minNeighborA = min(min(aR, aL), min(aD, aU));
    if (minNeighborA < 0.1)
        return;

    vec3 base = result.rgb;
    float visibility = smoothstep(0.04, 0.20, max3(base));
    int flags = int(params.x);
    int region = flags & 15;
    float t = params.y / 30.0;
    int palette = styleParams.y > 0.5 ? int(styleParams.y + 0.5) : ((flags >> 11) & 7);
    float sunPhase = camera.w;
    float sunSin = sunPhase >= 0.0 ? sin(sunPhase * kTwoPi) : 1.0;
    bool spellEmit = abs(tag.a - (253.0 / 255.0)) <= 0.003;
    bool actor = tag.a < 0.9;
    bool ground = tag.a > 0.98 && !spellEmit;
    vec2 maskToSrc = srcRect.zw / max(maskRect.zw, vec2(1.0));
    float outScale = max(maskToSrc.y, 1.0);
    float aa = 1.0 / outScale;
    float sizeScale = clamp(pow(outScale, -0.55), 0.22, 1.0);

    bool interiorGround = ground && minNeighborA > 0.98 &&
                          pCell.x >= 1.0 && pCell.y >= 1.0 &&
                          pCell.x < maskRect.z - 1.0 && pCell.y < maskRect.w - 1.0;
    if ((flags & 32768) != 0 && interiorGround)
        base = max(base + (detail(fragPx, srcMin, srcMax, base) - base) * fxScale.y, vec3(0.0));
    bool doDaylight = ((flags & 65536) != 0) && sunPhase >= 0.0;
    if (palette != 0 || doDaylight)
    {
        float dayMix = 0.0;
        if (doDaylight)
        {
            float emitLin = smoothEmitEnergy(p);
            float pixelGlow = smoothstep(0.28, 0.85, max3(base));
            float protect = smoothstep(0.05, 0.55, emitLin) * pixelGlow;
            float coreGlow = smoothstep(0.72, 0.98, max3(base)) * smoothstep(0.008, 0.12, emitLin);
            dayMix = (actor ? 0.62 : 1.0) * (1.0 - max(protect, coreGlow * 0.85));
        }
        base = gradeAndDaylight(base, palette, sunPhase, sunSin, dayMix);
    }
    if (actor)
    {
        result.rgb = mix(result.rgb, base, visibility);
        return;
    }

    vec2 cam = camera.xy;
    float yaw = camera.z;
    int mode = styleParams.x > 0.5 ? int(styleParams.x + 0.5) : ((flags >> 8) & 7);

    if ((flags & 16384) != 0)
    {
        vec2 mp = p - cam * 0.45;
        float bank = sin(mp.y * 0.062 + sin(mp.x * 0.022 + t * 0.22) + t * 0.14);
        float mist = smoothstep(-0.55, 1.0, bank) * (0.065 - vUv.y * 0.04) * fxScale.x;
        vec3 mistColor = doDaylight
                             ? mix(vec3(0.28, 0.36, 0.52), vec3(0.72, 0.78, 0.85),
                                   smoothstep(-0.35, 0.45, sunSin))
                             : vec3(0.68, 0.75, 0.83);
        base = mix(base, mistColor, mist);
    }
    if ((flags & 32) != 0)
    {
        float daylightWeight = smoothstep(-0.45, 0.65, sunSin);
        vec2 cp = p - cam * 0.40;
        float cloud = sin(cp.x * 0.022 + t * 0.17) + cos(cp.y * 0.036 + t * 0.11);
        base *= 1.0 - vec3(0.16, 0.125, 0.068) * mix(0.32, 1.0, daylightWeight) *
                          smoothstep(-0.2, 1.65, cloud);
        if (region == 2)
        {
            float canopy = sin(cp.x * 0.27 + t) + sin(cp.y * 0.29 + cloud) +
                           sin(dot(cp, vec2(0.19, 0.15)) - t * 0.5);
            float shafts = sin(dot(cp, vec2(0.063, 0.027)) + cloud * 0.45);
            float sun = smoothstep(1.1, 2.9, canopy) + 0.50 * smoothstep(0.70, 1.0, shafts);
            base += mix(vec3(0.016, 0.024, 0.048), vec3(0.13, 0.105, 0.050), daylightWeight) * sun;
        }
    }
    if ((flags & 64) != 0)
        base = max(base + (water(pCell, t, base, maskToSrc) - base) * fxScale.z, vec3(0.0));
    int reflMask = int(reflectParams.z + 0.5);
    if (reflectParams.x > 0.001 && reflMask > 0 && ground)
        base = planarReflection(pCell, t, base, maskToSrc, reflectParams.x, reflectParams.y, reflMask);
    if ((flags & 16) != 0 && !(mode == 4 && region == 2))
        base += particles(p, t, region, cam, yaw, aa, sizeScale) * fxScale.w;
    if (mode != 0)
        base += weather(p, t, mode, cam, yaw, aa, sizeScale);
    if ((flags & 128) != 0)
    {
        float stepPhase = params.y / 10.0;
        float age = fract(stepPhase);
        float side = mod(floor(stepPhase), 2.0) * 2.0 - 1.0;
        vec2 d = p - params.zw - vec2(side * (3.0 + age * 6.0), 2.0 - age * 4.0);
        float flecks =
            max(0.0, 1.0 - length(d) * 0.55) + max(0.0, 1.0 - length(d + vec2(3.0, 1.0)));
        base += (region == 2 ? vec3(0.12, 0.18, 0.03) : vec3(0.22, 0.17, 0.11)) * flecks *
                (1.0 - age) * tintParams.w;
    }

    if (fogParams.a > 0.001)
    {
        float fogAmt = fogParams.a * clamp(1.0 - vUv.y * 0.55, 0.25, 1.0);
        float depth = sampleViewDepth(p);
        if (depth > 0.0 && styleParams.w > 0.0)
            fogAmt = max(fogAmt * 0.45, 1.0 - exp2(-depth * fogParams.a * styleParams.w * kLog2E));
        base = mix(base, fogParams.rgb, clamp(fogAmt, 0.0, 0.48));
    }
    if (any(notEqual(tintParams.rgb, vec3(1.0))))
        base *= tintParams.rgb;
    vec3 finalRgb = reflectParams.w > 0.5 ? max(base, vec3(0.0)) : clamp(base, 0.0, 1.0);
    result.rgb = mix(result.rgb, finalRgb, visibility);
}
