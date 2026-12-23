#version 450

layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 FragColor;

layout(set = 2, binding = 0) uniform sampler2D texWorld;
layout(set = 2, binding = 1) uniform sampler2D texGameUI;
layout(set = 2, binding = 2) uniform sampler2D texTopFade;

layout(set = 3, binding = 0) uniform LayerCompositeUbo
{
    vec4 srcRect;     // x, y, w, h in world pixels
    vec4 layerUvRect; // u0, v0, du, dv in normalized per-page layer UVs
    vec2 texSize;     // world texture width, height
    vec2 flags;       // x = has_ui (0/1), y = has_top (0/1)
    vec4 modeInfo;    // x = mode (0=Composite, 1=WorldOnly, 2=GameUIOnly, 3=TopFadeOnly), y = transition_polish, z = hdr_active
};

float InterleavedGradientNoise(vec2 px)
{
    return fract(52.9829189 * fract(dot(px, vec2(0.06711056, 0.00583715))));
}

vec3 CheckerBackdrop(vec2 px)
{
    ivec2 cell = ivec2(floor(px / 12.0));
    float odd = float((cell.x + cell.y) & 1);
    return mix(vec3(0.06, 0.07, 0.09), vec3(0.11, 0.13, 0.16), odd);
}

void main()
{
    vec2 worldUv = (srcRect.xy + vUv * srcRect.zw) / max(texSize, vec2(1.0));
    vec2 layerUv = layerUvRect.xy + vUv * layerUvRect.zw;
    vec3 world = texture(texWorld, worldUv).rgb;
    vec4 uiLayer = flags.x > 0.5 ? texture(texGameUI, layerUv) : vec4(0.0, 0.0, 0.0, 1.0);
    vec4 topLayer = flags.y > 0.5 ? texture(texTopFade, layerUv) : vec4(0.0, 0.0, 0.0, 1.0);

    int mode = int(modeInfo.x + 0.5);
    if (mode == 1)
    {
        FragColor = vec4(world, 1.0);
        return;
    }
    if (mode == 2)
    {
        vec3 bg = CheckerBackdrop(gl_FragCoord.xy);
        vec3 col = clamp(bg * uiLayer.a + uiLayer.rgb, 0.0, 1.0);
        FragColor = vec4(col, 1.0);
        return;
    }
    if (mode == 3)
    {
        vec3 bg = CheckerBackdrop(gl_FragCoord.xy);
        vec3 col = clamp(bg * topLayer.a + topLayer.rgb, 0.0, 1.0);
        FragColor = vec4(col, 1.0);
        return;
    }

    vec3 outCol = world;
    if (flags.x > 0.5)
    {
        // Keep opaque GameUI at paper-white (<= 1.0) while passing HDR world bloom (> 1.0)
        // through transparent areas untouched.
        vec3 uiRgb = uiLayer.a < 0.01 ? clamp(uiLayer.rgb, 0.0, 1.0) : uiLayer.rgb;
        outCol = max(outCol * uiLayer.a + uiRgb, vec3(0.0));
    }
    if (flags.y > 0.5)
    {
        float polish = clamp(modeInfo.y, 0.0, 1.0);
        bool hdrActive = modeInfo.z > 0.5;
        float topAlpha = topLayer.a;
        vec3 topRgb = topAlpha < 0.01 ? clamp(topLayer.rgb, 0.0, 1.0) : topLayer.rgb;
        if (polish > 0.001 && topAlpha > 0.002 && topAlpha < 0.998)
        {
            // Gentle perceptual curve smoothing keeping exact 0.0 and 1.0 endpoints.
            float smoothA = topAlpha * topAlpha * (3.0 - 2.0 * topAlpha);
            topAlpha = mix(topAlpha, smoothA, polish * 0.65);
        }
        outCol = max(outCol * topAlpha + topRgb, vec3(0.0));
        if (polish > 0.001 && topAlpha > 0.002 && topAlpha < 0.998)
        {
            // Triangular-PDF IGN sub-5-bit debanding (+/- 0.5/31.0), zeroed at pure black/full.
            float peak = max(outCol.r, max(outCol.g, outCol.b));
            if (peak > 0.002 && (hdrActive || peak < 0.998))
            {
                float n1 = InterleavedGradientNoise(gl_FragCoord.xy);
                float n2 = InterleavedGradientNoise(gl_FragCoord.xy + vec2(17.0, 31.0));
                float tri = (n1 + n2) - 1.0;
                float amp = (0.5 / 31.0) * polish;
                outCol = hdrActive ? max(outCol + vec3(tri * amp), vec3(0.0))
                                   : clamp(outCol + vec3(tri * amp), 0.0, 1.0);
            }
        }
    }
    FragColor = vec4(outCol, 1.0);
}
