module bof3_light_sources;

import light_coverage;
import psx_texel;
import spell_light_profiles;

// Keep the painted violet shadows under the cool light of the clearer facets.
float3 crystalTint(float clarity)
{
    return lerp(float3(0.43, 0.55, 1.0), float3(0.29, 0.87, 1.0), clarity);
}

// Both the native facets and their transmitted light share this material ID.
// The square white flash on the mesh page is a separate effect.
public bool chrysmFacet(PsxVertOut v, uint page)
{
    if (page == 0x3bu)
        return v.clut >= 0x78c3u && v.clut <= 0x78c5u &&
               any(v.uvBounds != int4(224, 48, 255, 79));
    return page == 0xbbu && v.clut == 0x7b00u &&
           (all(v.uvBounds == int4(168, 0, 207, 39)) ||
            all(v.uvBounds == int4(208, 0, 239, 23)) ||
            all(v.uvBounds == int4(208, 24, 231, 47)));
}

// Profiles use the modulated texel so palette cycling, Gouraud fades and moving effects
// drive the light. Return a negative gain for the ordinary additive threshold.
public float effectGain(PsxVertOut v, uint page, int tag, int activeLuminous, int elementHint,
                        inout float3 color)
{
    bool battle = fragUbo.texScaleRect.y != 0;
    float peak = max(color.r, max(color.g, color.b));
    if (v.textureMode == 0u)
    {
        if (tag == 130 && !battle)
        {
            // The barrier's solid line owns the core. Only the two fading ribbons scatter.
            int atlas = fragUbo.texScaleRect.x;
            if (page == 0x2fu && (atlas == kStationAtlas || atlas == kRelayAtlas))
                return lerp(0.52, 0.78, smoothstep(0.22, 0.50, peak));
            return 1.0;
        }
        if (battle)
            return evalUntexturedBattleSpellGain(page, v.tpage, v.dither, activeLuminous, elementHint,
                                                 color);
        return -1.0;
    }

    if (tag == 129 && (fragUbo.fragCtrl.z & kMaskFlagChrysm) != 0u && chrysmFacet(v, page))
    {
        float time = float(fragUbo.fragCtrl.w);
        bool shard = page == 0xbbu;
        if ((fragUbo.fragCtrl.z & kMaskFlagWorldLights) != 0u)
        {
            // The broad facets share a slow breathing envelope. Their changing
            // palette already supplies high-frequency specular detail.
            float glass = smoothstep(0.42, 0.80, peak);
            float shimmer = 0.98 + 0.02 * sin(time * 0.052);
            color = crystalTint(glass) * peak * shimmer;
            return (shard ? 0.90 : 0.70) * smoothstep(0.25, 0.74, peak);
        }
        float shimmer = 0.93 + 0.036 * sin(time * 0.193 + float(v.clut & 7u)) +
                        0.022 * sin(time * 0.431 + 1.7) + 0.012 * sin(time * 0.719 + 0.6);
        color *= float3(0.82, 0.65, 1.0) * shimmer;
        return (shard ? 0.80 : 0.58) * smoothstep(0.28, 0.78, peak);
    }
    if (!battle)
    {
        // The Deis seal has a dim reverse face. Both halves conduct the same
        // turquoise light. Leave the low, transparent foot of the pyramid open
        // to the floor, its shadows and the single projected core light.
        if ((tag == 128 || tag == 129) && (fragUbo.fragCtrl.z & kMaskFlagWorldLights) != 0u &&
            fragUbo.texScaleRect.x == kAngelTowerAtlas && page == 0xb7u && v.clut == 0x7980u)
        {
            int4 b = v.uvBounds;
            bool tip = b.y == 0 && b.w == 31 &&
                       (b.x == 32 || b.x == 48 || b.x == 128 || b.x == 144);
            bool folded = b.x == 0 || b.x == 80 || b.x == 96 || b.x == 176;
            bool edge = b.w == 95 && b.y == (folded ? 64 : 32);
            bool strip = tag == 129 && (tip || edge) && b.x < 192 &&
                         b.z == b.x + 15 && (b.x & 15) == 0;
            bool spin = tag == 128 && (all(b == int4(0, 0, 95, 95)) ||
                                        all(b == int4(240, 0, 255, 15)));
            if (spin || strip)
            {
                float core = smoothstep(0.20, 0.63, peak);
                color = lerp(float3(0.08, 0.73, 0.67), float3(0.63, 1.0, 0.94), core) * peak;
                return 0.56 * smoothstep(0.19, 0.44, peak);
            }
        }
        // Six tiles form the rotating prism in the Plant. The glass itself
        // supplies the variation, so a second oscillation would beat against it.
        if (tag == 129 && (fragUbo.fragCtrl.z & kMaskFlagWorldLights) != 0u &&
            fragUbo.texScaleRect.x == kPlantAtlas && page == 0xb5u && v.clut == 0x79c0u)
        {
            int2 cell = v.uvBounds.xy;
            if (all(v.uvBounds.zw == cell + 15) && all((cell & 15) == 0) &&
                cell.x >= 0 && cell.x <= 32 && cell.y >= 224 && cell.y <= 240)
            {
                color = crystalTint(smoothstep(0.26, 0.76, peak)) * peak;
                return 0.38 * smoothstep(0.12, 0.58, peak);
            }
        }
        // Plant sparks share a palette with the crystal but use a single radial cell.
        if (page == 0x3bu && v.clut == 0x78c5u && all(v.uvBounds == int4(224, 48, 255, 79)))
            return 0.72 * smoothstep(0.12, 0.48, peak);
        // Dragon shrine / healing spring / save diary / lighthouse beacon on field effect pages.
        // Reject neutral white UI, text, and stone terrain via strict chroma gating.
        float chroma = peak - min(color.r, min(color.g, color.b));
        if (chroma > 0.16 && peak > 0.34 && (tag == 129 || tag == 130))
        {
            bool coolBeacon = color.b > color.r + 0.10 && color.g > color.r;
            bool healBeacon = color.g > color.r + 0.10 && color.g > color.b * 0.85;
            bool warmBeacon = color.r > color.b + 0.18 && color.g > color.b + 0.06;
            if (coolBeacon)
            {
                color *= float3(0.76, 0.94, 1.0);
                return 0.54 * smoothstep(0.32, 0.82, peak);
            }
            if (healBeacon)
            {
                color *= float3(0.56, 1.0, 0.76);
                return 0.48 * smoothstep(0.32, 0.82, peak);
            }
            if (warmBeacon)
            {
                color *= float3(1.0, 0.72, 0.32);
                return 0.50 * smoothstep(0.35, 0.86, peak);
            }
        }
        return -1.0;
    }

    return evalAtlasBattleSpellGain(page, v.clut, v.uvBounds, activeLuminous, elementHint, color);
}

public bool isInterfaceSprite(PsxVertOut v, uint page)
{
    uint pageIdx = page & 0x1fu;
    // Font and selection panels can appear on effect layers.
    return v.textureMode != 0u &&
           (pageIdx == 0x0fu ||
            (fragUbo.texScaleRect.y != 0 && pageIdx == 0x1eu && v.clut == 0x7e81u));
}

public bool isTransparentOverlay(PsxVertOut v, uint page)
{
    // Both sizes of the Middle Sea cloud pair share a palette. Neither the
    // additive cloud nor its subtractive shadow replaces the surface below.
    return (page == 0x3bu || page == 0x5bu) && v.clut == 0x78cbu &&
           (all(v.uvBounds == int4(0, 160, 79, 239)) ||
            all(v.uvBounds == int4(80, 192, 127, 239)));
}

// Pure white is meaningful only on a known wick. Metal, pale stone, smoke and
// interface glyphs can have exactly the same RGB elsewhere in the atlas.
float3 wickLight(float3 color, float warm, float3 amber, float flicker)
{
    float white = smoothstep(0.82, 0.98, min(color.r, min(color.g, color.b)));
    float3 tint = lerp(amber, float3(1.0, 0.84, 0.55), white);
    return tint * (max(warm, white) * flicker);
}

// FieldEnvironment.light_atlas selects the mounted surface family. Exact page,
// palette and cell checks keep shared artwork and mixed replacement packs safe.
static const int kCampAtlas = 1;
static const int kManorAtlas = 2;
static const int kHearthAtlas = 3;
static const int kMagmaAtlas = 4;
static const int kStationAtlas = 5;
static const int kDreamAtlas = 6;
static const int kWhelpAtlas = 7;
static const int kVolcanoAtlas = 8;
static const int kMarketAtlas = 9;
static const int kLockAtlas = 10;
static const int kBridgeAtlas = 11;
static const int kTidalAtlas = 12;
static const int kSanctuaryAtlas = 13;
static const int kPlantAtlas = 14;
static const int kWyndiaAtlas = 15;
static const int kTableLightsAtlas = 16;
static const int kRelayAtlas = 17;
static const int kOilLampAtlas = 18;
static const int kForgeAtlas = 19;
static const int kAngelTowerAtlas = 20;

bool hasHearth(int atlas)
{
    return atlas == kHearthAtlas || atlas == kForgeAtlas;
}

// Relay plinths share their ochre pigment and even one VRAM cell with the Plant's straw.
// Only the illuminated inset belongs to the mounted relay set.
bool relayInset(int atlas, uint page, uint clut, int4 b)
{
    if (!all(b.zw - b.xy == 15))
        return false;
    if (atlas == kWyndiaAtlas)
        return page == 0x97u && clut == 0x7a40u && all(b.xy == int2(80, 48));
    if (hasHearth(atlas))
        return page == 0x95u && clut == 0x7a00u && all(b.xy == int2(160, 224));
    if (atlas != kRelayAtlas)
        return false;
    if (page == 0x97u && b.x == 160)
        return (clut == 0x79c0u && b.y == 224) || (clut == 0x7a00u && b.y == 144);
    return page == 0x99u &&
           ((clut == 0x7a80u && (b.x == 112 || b.x == 160) && b.y == 224) ||
            (clut == 0x7a40u && b.x == 32 && b.y == 240));
}

// Active status glass keeps its painted hue. A dark switch, silver bezel or green
// floor plate must remain a receiver even when it shares the cabinet's palette.
float3 instrumentLight(int atlas, uint page, uint clut, int4 b, float3 paint, float threshold)
{
    if (b.z - b.x != 15)
        return 0.0;
    bool bridge = atlas == kBridgeAtlas && page == 0x99u && clut == 0x7980u &&
                  ((b.y == 64 && b.w == 79 && (b.x == 176 || b.x == 192 || b.x == 208)) ||
                   (b.x == 224 && b.y == 32 && b.w == 55));
    bool hub = atlas == kLockAtlas && page == 0x99u;
    bool switchLamp = hub && ((clut == 0x7a80u && b.x == 128 && b.y == 112 && b.w == 159) ||
                              (clut == 0x7a40u && ((b.x == 176 && b.y == 112 && b.w == 159) ||
                                                  (b.x == 112 && b.y == 0 && b.w == 35))) ||
                              (clut == 0x7a00u && (b.x == 176 || b.x == 192) && b.y == 0 && b.w == 47));
    bool inset = atlas == kLockAtlas && page == 0x97u && clut == 0x79c0u &&
                 b.x == 16 && b.y == 240 && b.w == 255;
    if (bridge || switchLamp || inset)
    {
        float green = smoothstep(0.15, 0.55, paint.g) *
                      smoothstep(0.11, 0.20, paint.g - max(paint.r, paint.b));
        if (green > 0.01)
            return float3(0.32, 1.0, 0.59) * (threshold + 0.15 * green);
    }
    bool display = hub &&
                   ((clut == 0x7a80u && b.x == 208 && b.y == 0 && b.w == 47) ||
                    (clut == 0x7a40u && b.w - b.y == 15 &&
                     ((b.x == 48 && (b.y == 144 || b.y == 208)) || (b.x == 192 && b.y == 192))));
    if (display)
    {
        float blue = smoothstep(0.51, 0.94, paint.b) * smoothstep(0.18, 0.40, paint.b - paint.r);
        if (blue > 0.01)
            return float3(0.32, 0.72, 1.0) * (threshold + 0.25 * blue);
    }
    return 0.0;
}

float3 paintedEmitter(PsxVertOut v, uint page, float3 pigment)
{
    int atlas = fragUbo.texScaleRect.x;
    int4 b = v.uvBounds;
    bool battle = fragUbo.texScaleRect.y != 0;
    float threshold = battle ? 0.72 : 0.62;
    if (atlas == kLockAtlas || atlas == kBridgeAtlas)
    {
        float3 indicator = instrumentLight(atlas, page, v.clut, b, pigment, threshold);
        if (any(indicator > 0.0))
            return indicator;
    }
    // Door readers have a red indicator beside a much brighter metal rim.
    // The amber lever in its resting state stays below the red separation gate.
    bool keypad = atlas == kStationAtlas && page == 0x97u && v.clut == 0x79c0u &&
                  all(b == int4(192, 112, 207, 127));
    bool lever = atlas == kRelayAtlas && page == 0x97u && v.clut == 0x7980u &&
                 all(b == int4(96, 32, 111, 47));
    if (keypad || lever)
    {
        float hot = smoothstep(0.54, 0.79, pigment.r) *
                    smoothstep(0.29, 0.49, pigment.r - max(pigment.g, pigment.b));
        if (hot > 0.01)
            return float3(1.0, 0.24, 0.10) * (threshold + 0.17 * hot);
    }
    if (relayInset(atlas, page, v.clut, b))
    {
        float amber = smoothstep(0.73, 0.95, pigment.r) * smoothstep(0.40, 0.68, pigment.g) *
                      smoothstep(0.34, 0.62, pigment.r - pigment.b);
        if (amber > 0.01)
            return float3(1.0, 0.65, 0.25) * (threshold + 0.21 * amber);
    }
    bool furnace = atlas == kMagmaAtlas && page == 0x97u && v.clut == 0x7940u &&
                   (b.x == 0 || b.x == 16) && (b.y == 128 || b.y == 144);
    bool arena = atlas == kMagmaAtlas && page == 0x99u &&
                 (v.clut == 0x7a00u || v.clut == 0x79c0u) &&
                 (b.x == 0 || b.x == 16) && (b.y == 80 || b.y == 96);
    bool tile = all(b.zw - b.xy == 15) && all((b.xy & 15) == 0);
    bool bed = atlas == kVolcanoAtlas && page == 0x95u && v.clut == 0x7900u &&
               b.x >= 96 && (b.y == 160 || b.y == 176);
    bool vein = atlas == kVolcanoAtlas && page == 0x97u && v.clut == 0x7980u;
    bool grate = atlas == kForgeAtlas && page == 0x99u && v.clut == 0x7a40u &&
                 (b.x == 192 || b.x == 208) && b.y == 176;
    if (tile && (arena || furnace || bed || vein || grate))
    {
        // Molten cells form one diffuse bed. Deep red coals hold steady while
        // the palette cycle moves the hotter amber ridges across its surface.
        float red = pigment.r - max(pigment.b, 0.55 * pigment.g);
        float fire = smoothstep(0.19, 0.41, red) *
                     smoothstep(grate ? 0.30 : 0.34, grate ? 0.54 : 0.63, pigment.r);
        if (fire > 0.01)
        {
            float ridge = smoothstep(0.075, 0.44, pigment.g);
            float energy = (vein || grate) ? (0.12 + 0.12 * ridge) : (0.065 + 0.138 * ridge);
            float3 amber = lerp(float3(1.0, 0.25, 0.064), float3(1.0, 0.57, 0.16), ridge);
            return amber * (threshold + energy * fire);
        }
    }
    // Emitai fights on the jade seal instead of the molten Dodai floor.
    if (tile && atlas == kMagmaAtlas && page == 0x97u && v.clut == 0x7980u &&
        b.x <= 128 && b.y >= 48 && b.y <= 160)
    {
        float jade = smoothstep(0.40, 0.69, pigment.g) * smoothstep(0.044, 0.12, pigment.g - pigment.r) *
                     smoothstep(0.13, 0.27, pigment.g - pigment.b);
        if (jade > 0.01)
            return float3(0.62, 1.0, 0.57) * (threshold + 0.11 * jade);
    }
    // Only the four glass ramps reach full intensity. Brass, carved
    // borders and full-colour character cells must never become lamps.
    if (atlas == kSanctuaryAtlas && page == 0x97u && v.clut == 0x7ac0u &&
        all(b.zw - b.xy == 15) && ((b.y == 192 && b.x < 192) || (b.y == 208 && b.x < 144)))
    {
        float peak = max(pigment.r, max(pigment.g, pigment.b));
        float hot = smoothstep(0.885, 0.97, peak);
        if (hot > 0.01)
        {
            bool pillar = b.y == 192 && b.x < 64;
            // Each return seal is one continuous source. A glint per tile
            // would leave seams across its nine ground cells.
            float glow = (pillar ? 0.22 : 0.095) * hot;
            if (pillar)
                glow *= 0.97 + 0.03 * sin(float(fragUbo.fragCtrl.w) * 0.073);
            return pigment * ((threshold + glow) / peak);
        }
    }
    if (atlas == kStationAtlas || atlas == kSanctuaryAtlas)
    {
        // A bank of small amber indicators spans both the upright and sloping faces.
        bool controls = page == 0x97u && v.clut == 0x7940u && b.z - b.x == 15 &&
                        ((b.x == 96 && ((b.y == 0 && b.w == 23) || (b.y == 24 && b.w == 31))) ||
                         ((b.x == 64 || b.x == 80) && ((b.y == 16 && b.w == 39) ||
                                                       (b.y == 40 && b.w == 47))));
        bool vent = page == 0x99u && v.clut == 0x7b00u && b.y == 64 &&
                    (b.x == 208 || b.x == 224 || b.x == 240) && all(b.zw - b.xy == 15);
        if (controls || vent)
        {
            float amber = smoothstep(0.75, 0.95, pigment.r) * smoothstep(0.32, 0.66, pigment.g) *
                          smoothstep(0.27, 0.52, pigment.r - pigment.b);
            if (amber > 0.01)
                return float3(1.0, 0.60, 0.22) * (threshold + 0.15 * amber);
        }
        bool bay = page == 0x99u && v.clut == 0x7980u && b.z - b.x == 15 &&
                   b.x >= 112 && b.x <= 160 && b.x % 16 == 0 &&
                   (((b.y == 48 || b.y == 64) && b.w - b.y == 15) || (b.y == 80 && b.w == 91));
        if (bay)
        {
            float cyan = min(pigment.g, pigment.b);
            float energy = smoothstep(0.42, 0.71, cyan) * smoothstep(0.17, 0.33, cyan - pigment.r);
            if (energy > 0.01)
                return float3(0.32, 1.0, 0.92) * (threshold + 0.09 * energy);
        }
        bool rail = page == 0x97u && v.clut == 0x79c0u && all(b == int4(0, 112, 15, 127));
        bool column = page == 0x99u && v.clut == 0x7a80u && b.x == 64 &&
                      (b.y == 16 || b.y == 32) && all(b.zw - b.xy == 15);
        bool panel = page == 0x95u && v.clut == 0x7900u && b.y == 0 && b.w == 47 &&
                     (b.x == 192 || b.x == 224);
        bool reader = page == 0x1bu && v.clut == 0x78c4u && all(b == int4(240, 0, 255, 15));
        if (panel || reader)
        {
            float led = smoothstep(0.60, 0.92, pigment.r) * smoothstep(0.25, 0.62, pigment.r - pigment.b);
            if (led > 0.01)
                return float3(1.0, 0.22, 0.08) * (threshold + 0.11 * led);
        }
        if (rail || column || panel)
        {
            float cyan = min(pigment.g, pigment.b);
            float energy = smoothstep(0.5, 0.92, cyan) * smoothstep(0.14, 0.46, cyan - pigment.r);
            if (energy > 0.01)
                return float3(0.20, 0.91, 1.0) * (threshold + 0.14 * energy);
        }
    }
    if (atlas == kLockAtlas && page == 0x95u && v.clut == 0x7980u && b.z - b.x == 15)
    {
        bool panel = b.y == 0 && b.w == 47 && (b.x == 32 || b.x == 48 || b.x == 96 || b.x == 112);
        bool lip = b.y == 96 && b.w == 111 && (b.x == 96 || b.x == 112);
        if (panel || lip)
        {
            // Door state lives in the selected tile. Never recolour a locked door green.
            float led = smoothstep(0.39, 0.79, max(pigment.r, pigment.g)) *
                        smoothstep(0.05, 0.17, abs(pigment.r - pigment.g));
            if (led > 0.01)
            {
                float3 tint = pigment.r > pigment.g ? float3(1.0, 0.30, 0.12) : float3(0.34, 1.0, 0.51);
                return tint * (threshold + 0.12 * led);
            }
        }
    }
    if (atlas == kBridgeAtlas && page == 0x99u && v.clut == 0x7980u &&
        all(b == int4(128, 112, 143, 127)))
    {
        float lamp = smoothstep(0.69, 0.93, pigment.r) * smoothstep(0.20, 0.40, pigment.r - pigment.b);
        if (lamp > 0.01)
            return float3(1.0, 0.69, 0.30) * (threshold + 0.085 * lamp);
    }
    if (atlas == kDreamAtlas && page == 0x99u && v.clut == 0x7940u &&
        all(b.zw - b.xy == 15) && b.z <= 79 && b.y >= 144)
    {
        // Only the luminous centre of the first dream's sky disc.
        float core = smoothstep(0.70, 0.96, pigment.b) * smoothstep(0.42, 0.83, pigment.g);
        if (core > 0.01)
            return float3(0.67, 0.58, 1.0) * (threshold + 0.075 * core);
    }
    if (atlas == kDreamAtlas && page == 0x97u && v.clut == 0x7940u &&
        all(b.zw - b.xy == 15) && b.x >= 192 && b.z <= 255 && b.x % 16 == 0 &&
        (b.y == 96 || b.y == 112 || ((b.x == 208 || b.x == 224) && (b.y == 144 || b.y == 160))))
    {
        float rune = smoothstep(0.62, 0.98, pigment.b) * smoothstep(0.12, 0.36, pigment.b - pigment.r);
        if (rune > 0.01)
            return float3(0.43, 0.75, 1.0) * (threshold + 0.11 * rune);
    }
    return 0.0;
}

// The eight animated 16 x 8 cells share one row. The surrounding stone
// and party sprites in the same bank retain their original height and paint.
// Each placement gives the field atlas, 8-bit page, palette and row.
static const int4 kGeneRows[] = {
    int4(kVolcanoAtlas, 0x89, 0x7c80, 240),
    int4(kTidalAtlas, 0x89, 0x7c84, 240),
    int4(kWyndiaAtlas, 0x89, 0x7c88, 232),
    int4(kTableLightsAtlas, 0x87, 0x7c08, 128),
    int4(kRelayAtlas, 0x8b, 0x7c84, 240),
    int4(kRelayAtlas, 0x8b, 0x7c80, 0),
    int4(0, 0x8d, 0x7c8c, 184),
    int4(0, 0x89, 0x7cc8, 240),
    int4(0, 0x8d, 0x7d40, 136),
    int4(0, 0x89, 0x7c84, 240),
    int4(0, 0x87, 0x7c08, 152),
    int4(0, 0x8b, 0x7c84, 168),
};

float3 geneEmitter(PsxVertOut v, uint page, float3 pigment)
{
    int4 b = v.uvBounds;
    if (b.x < 80 || b.z > 207 || (b.x & 15) != 0 || any(b.zw - b.xy != int2(15, 7)))
        return 0.0;

    int atlas = fragUbo.texScaleRect.x;
    int4 key = int4(atlas, int(page), int(v.clut), b.y);
    bool gene = false;
    [unroll]
    for (int i = 0; i < kGeneRows.getCount(); ++i)
        gene = gene || all(key == kGeneRows[i]);
    // The common atlas also carries blue costumes. The gene cycles
    // between amethyst and silver, never saturated cyan.
    if (!gene || (atlas == 0 && pigment.g > pigment.r + 0.10))
        return 0.0;

    float facet = smoothstep(0.42, 0.81, pigment.b) *
                  smoothstep(0.09, 0.38, pigment.b - pigment.g);
    float core = smoothstep(0.36, 0.84, min(pigment.g, pigment.b));
    float glow = max(0.78 * facet, core);
    return glow > 0.01 ? crystalTint(0.45 + 0.55 * core) * (0.62 + 0.19 * glow) : 0.0;
}

// Loose ore is shaded with the crates. The broken vein crosses the pit
// floor, its raised lip, the rock face and two planks beside the blast.
float3 mineCrystal(PsxVertOut v, uint page, float3 pigment, bool battle)
{
    int4 b = v.uvBounds;
    bool tile = all(b.zw - b.xy == 15);
    bool ore = tile && page == 0x95u && v.clut == 0x7900u && b.x == 176 &&
               (b.y == 224 || b.y == 240);
    bool bed = (fragUbo.fragCtrl.z & kMaskFlagChrysm) != 0u &&
               page == 0x97u && v.clut == 0x7a00u &&
               (all(b == int4(0, 112, 15, 127)) ||
                (b.y == 80 && b.w == 111 &&
                 ((b.x >= 96 && b.z <= 159) || (b.x >= 192 && b.z <= 255))));
    bool rock = page == 0x97u && v.clut == 0x7980u &&
                (all(b.xy == int2(80, 144)) || all(b.xy == int2(64, 160)));
    bool plank = page == 0x99u && (v.clut == 0x7ac0u || v.clut == 0x7a40u) &&
                 (b.y == 0 || b.y == 112) && (b.x == 16 || b.x == 32 || b.x == 144 || b.x == 160);
    bool chips = tile && (rock || plank);
    if (!ore && !bed && !chips)
        return 0.0;
    float blue = pigment.b - max(pigment.r, pigment.g);
    float glow = ore ? smoothstep(0.10, 0.35, pigment.b) * smoothstep(0.04, 0.12, blue)
                     : smoothstep(0.42, 0.92, pigment.b) * smoothstep(0.12, 0.36, blue);
    float strength = ore ? 0.050 : (bed ? 0.154 : 0.10);
    return glow > 0.01 ? crystalTint(glow) * ((battle ? 0.72 : 0.62) + strength * glow) : 0.0;
}

static const float kIndoorFieldEmitThresh = 0.62;
static const float kIndoorBattleEmitThresh = 0.72;
static const float kIndoorVertGateMin = 0.42;
static const float kIndoorVertGateMax = 0.49;
static const float kIndoorMinEmitterWeight = 0.08;
static const float3 kIndoorFlameTint = float3(1.0, 0.62, 0.20);
static const float3 kIndoorWindowTint = float3(1.0, 0.88, 0.62);
static const float3 kIndoorTechBlueTint = float3(0.32, 0.72, 1.0);
static const float3 kIndoorTechCyanTint = float3(0.24, 0.94, 1.0);
static const float3 kIndoorEmeraldTint = float3(0.36, 1.0, 0.64);
static const float3 kIndoorVioletTint = float3(0.76, 0.52, 1.0);
static const float kIndoorFlameHeadroom = 0.38;
static const float kIndoorWindowHeadroom = 0.36;
static const float kIndoorTechHeadroom = 0.36;
static const float kIndoorMagicHeadroom = 0.34;
static const float kIndoorMaxWindowPeak = 0.98;
static const float kIndoorMaxMagicPeak = 0.96;

// Pale linen and varnished wood pass the same brightness tests as a flame.
// Require a lamp or a fire cell before giving warm pigment any light or flicker.
bool paintedFire(int atlas, uint page, uint clut, int4 b)
{
    if (page == 0x1bu)
        return clut == 0x78c7u && all(b == int4(240, 0, 247, 7));
    if (page == 0x97u)
        return atlas == kCampAtlas && clut == 0x7980u && b.x == 144 &&
               (b.y == 96 || b.y == 112) && all(b.zw - b.xy == 15);
    if (page != 0x99u)
        return false;
    bool sconce = clut == 0x7ac0u && all(b == int4(128, 192, 143, 239));
    bool lantern = clut == 0x7b00u && b.x == 0 && b.z == 7 &&
                   (b.y == 232 || b.y == 244) && b.w - b.y == 11;
    bool brazier = clut == 0x7a40u && (b.x == 48 || b.x == 56) && b.y == 248 &&
                   all(b.zw - b.xy == 7);
    bool stove = hasHearth(atlas) && clut == 0x7a00u &&
                 (b.x == 96 || b.x == 112) && b.y == 160 && all(b.zw - b.xy == 15);
    return sconce || lantern || brazier || stove;
}

float3 indoorArchitecturalEmitter(PsxVertOut v, uint page, float3 pigment)
{
    float peak = max(pigment.r, max(pigment.g, pigment.b));
    float minC = min(pigment.r, min(pigment.g, pigment.b));
    float chroma = peak - minC;
    float luma = dot(pigment, float3(0.2126, 0.7152, 0.0722));
    float vertPeak = max(v.vertexColor.r, max(v.vertexColor.g, v.vertexColor.b));
    bool battle = fragUbo.texScaleRect.y != 0;
    float threshold = battle ? kIndoorBattleEmitThresh : kIndoorFieldEmitThresh;
    float time = float(fragUbo.fragCtrl.w);

    // Gate automatic indoor architectural emitters by PS1 vertex brightness so shaded
    // rugs, dark wood, and trim never self-emit.
    float vGate = smoothstep(kIndoorVertGateMin, kIndoorVertGateMax, vertPeak);

    // Only real flames flicker. Gold glints in the dream path keep a steady glow.
    float flame = smoothstep(0.80, 0.96, pigment.r) * smoothstep(0.38, 0.68, pigment.g) *
                  smoothstep(0.34, 0.62, pigment.r - pigment.b) * smoothstep(0.36, 0.62, chroma) *
                  vGate;
    if (flame > kIndoorMinEmitterWeight)
    {
        if (fragUbo.texScaleRect.x == kDreamAtlas)
            return kIndoorWindowTint * min(threshold + 0.18 * flame, kIndoorMaxWindowPeak);
        if (!paintedFire(fragUbo.texScaleRect.x, page, v.clut, v.uvBounds))
            return 0.0;
        float phase = float(v.uvBounds.x * 37 + v.uvBounds.y * 17) * 0.13;
        float flicker =
            time > 0.0
                ? (0.93 + 0.040 * sin(time * 0.193 + phase) +
                   0.025 * sin(time * 0.431 + phase * 1.7 + 1.1))
                : 1.0;
        return kIndoorFlameTint * min(threshold + kIndoorFlameHeadroom * flame * flicker, 1.0);
    }

    // The dream path has pale highlights as well as saturated gold.
    float win = smoothstep(0.85, 0.98, peak) * smoothstep(0.76, 0.90, luma) *
                smoothstep(0.09, 0.22, pigment.r - pigment.b) *
                smoothstep(0.03, 0.12, pigment.g - pigment.b) * vGate;
    if (fragUbo.texScaleRect.x == kDreamAtlas && win > kIndoorMinEmitterWeight)
        return kIndoorWindowTint * min(threshold + kIndoorWindowHeadroom * win, kIndoorMaxWindowPeak);

    // Cool cyan / electric blue tech panels, gauges, and consoles.
    float cyan = min(pigment.g, pigment.b);
    float cyanGlow = smoothstep(0.68, 0.94, cyan) * smoothstep(0.24, 0.50, cyan - pigment.r);
    float blueGlow = smoothstep(0.82, 0.97, pigment.b) *
                     smoothstep(0.44, 0.68, pigment.b - pigment.r) * smoothstep(0.42, 0.65, chroma);
    float tech = max(cyanGlow, blueGlow) * vGate;
    if (tech > kIndoorMinEmitterWeight)
        return lerp(kIndoorTechBlueTint, kIndoorTechCyanTint, smoothstep(0.45, 0.82, pigment.g)) *
               min(threshold + kIndoorTechHeadroom * tech, kIndoorMaxWindowPeak);

    // Vivid emerald / violet magic runes, crystals, and shrines.
    float emGlow = smoothstep(0.80, 0.96, pigment.g) *
                   smoothstep(0.32, 0.58, pigment.g - max(pigment.r, pigment.b)) * vGate;
    if (emGlow > kIndoorMinEmitterWeight)
        return kIndoorEmeraldTint * min(threshold + kIndoorMagicHeadroom * emGlow, kIndoorMaxMagicPeak);

    float vioGlow = smoothstep(0.80, 0.96, pigment.b) * smoothstep(0.45, 0.72, pigment.r) *
                    smoothstep(0.28, 0.52, pigment.b - pigment.g) * smoothstep(0.36, 0.60, chroma) *
                    vGate;
    if (vioGlow > kIndoorMinEmitterWeight)
        return kIndoorVioletTint * min(threshold + kIndoorMagicHeadroom * vioGlow, kIndoorMaxMagicPeak);

    return 0.0;
}

public void applyFieldSources(PsxVertOut v, uint pageKey, float tag, bool transient, int2 resolved,
                              inout bool additive, inout float3 color)
{
    bool worldLights = (fragUbo.fragCtrl.z & kMaskFlagWorldLights) != 0u;
    bool indoor = (fragUbo.fragCtrl.z & kMaskFlagIndoorScene) != 0u;
    float3 pigment = color;
    bool steam =
        pageKey == 0x3bu && v.clut == 0x78cau && all(v.uvBounds == int4(224, 48, 255, 79));
    if (additive && (fragUbo.texScaleRect.y == 0 || steam))
    {
        float peak = max(color.r, max(color.g, color.b));
        float chroma = peak - min(color.r, min(color.g, color.b));
        color *= smoothstep(0.06, 0.18, chroma);
    }
    if (worldLights && v.textureMode == 0u && tag > 253.5 && tag < 254.5 &&
        pageKey == 0x95u && all(round(255.0 * color) == float3(208.0, 184.0, 152.0)))
    {
        // The warm backplane sits behind a separate cutout. The window
        // frame overwrites the mask and only exposed panes reach the room.
        additive = true;
        color = float3(0.77, 0.65, 0.46);
        return;
    }
    if (worldLights && fragUbo.texScaleRect.y == 0 && pageKey == 0x9bu && int(round(tag)) == 128)
    {
        int atlas = fragUbo.texScaleRect.x;
        bool wall = (atlas == kWyndiaAtlas || atlas == kMagmaAtlas) && v.clut == 0x7b00u;
        bool tower = atlas == kOilLampAtlas && v.clut == 0x7a80u;
        bool bank = v.clut >= 0x79c0u && v.clut <= 0x7ac0u && v.clut % 64u == 0;
        bool table = atlas == kTableLightsAtlas && bank;
        bool inn = bank && (hasHearth(atlas) || atlas == kRelayAtlas);
        bool candle = all(v.uvBounds == int4(128, 232, 143, 255));
        float tip = -1.0;
        if ((table || inn || wall) && candle)
            tip = 1.0 - smoothstep(239.0, 243.0, float(resolved.y));
        else if (table && v.clut == 0x7a00u && all(v.uvBounds == int4(128, 192, 159, 231)))
        {
            // The three flames sit at different heights on a shared brass stand.
            float wick = resolved.x < 139 ? 207.0 : (resolved.x < 149 ? 202.0 : 200.0);
            tip = 1.0 - smoothstep(wick, wick + 2.0, float(resolved.y));
        }
        else if ((tower && candle) || (table && all(v.uvBounds == int4(192, 232, 207, 255))))
            tip = 1.0 - smoothstep(2.0, 4.0, abs(float(resolved.y) - 243.5));
        if (tip >= 0.0)
        {
            float hot = smoothstep(0.66, 0.94, pigment.r) * smoothstep(0.22, 0.52, pigment.g);
            additive = true;
            color = wickLight(pigment, hot, float3(1.0, 0.55, 0.21), 0.95 * tip);
            return;
        }
    }
    // The hall's glass partitions carry small green indicators. Leave the panes
    // translucent so they do not erase the party's depth or cast as a solid wall.
    if (worldLights && fragUbo.texScaleRect.x == kStationAtlas && fragUbo.texScaleRect.y == 0 &&
        pageKey == 0xb9u && v.clut == 0x7ac0u && (round(tag) == 128.0 || round(tag) == 129.0) &&
        v.uvBounds.y == 208 && v.uvBounds.w == 255 && v.uvBounds.z - v.uvBounds.x == 15 &&
        (v.uvBounds.x == 0 || v.uvBounds.x == 48 || v.uvBounds.x == 80 || v.uvBounds.x == 160))
    {
        float led = smoothstep(0.55, 0.86, pigment.g) *
                    smoothstep(0.14, 0.30, pigment.g - max(pigment.r, pigment.b));
        if (led > 0.01)
        {
            additive = true;
            color = float3(0.34, 1.0, 0.54) * (0.62 + 0.19 * led);
            return;
        }
    }
    // The camp lantern uses an averaged sprite, with the flame on a dedicated atlas cell.
    if (fragUbo.texScaleRect.x == kCampAtlas && pageKey == 0x9bu && v.clut == 0x7a40u &&
        all(v.uvBounds == int4(128, 216, 143, 255)))
    {
        additive = true;
        float wick = smoothstep(0.77, 0.96, color.r) * smoothstep(0.44, 0.64, color.g);
        float time = float(fragUbo.fragCtrl.w);
        float flame = 0.90 + 0.048 * sin(time * 0.193) + 0.030 * sin(time * 0.431 + 1.1) +
                      0.018 * sin(time * 0.719 + 2.4) + 0.010 * sin(time * 1.13 + 0.5);
        float3 amber = float3(1.0, 0.54, 0.14);
        color = worldLights ? wickLight(pigment, wick, amber, flame) : amber * wick * flame;
    }
    if (tag > 252.5 && tag < 253.5)
    {
        additive = true;
        float wick = smoothstep(0.60, 0.84, color.r) * smoothstep(0.27, 0.45, color.g) *
                     smoothstep(0.12, 0.30, color.r - color.b);
        float time = float(fragUbo.fragCtrl.w);
        float flicker = 0.91 + 0.044 * sin(time * 0.211) + 0.028 * sin(time * 0.487 + 0.9) +
                        0.016 * sin(time * 0.823 + 2.1);
        float3 amber = float3(1.0, 0.50, 0.11);
        if (worldLights && fragUbo.texScaleRect.x == kManorAtlas && v.clut == 0x7a40u)
        {
            // The tiny flame is painted directly on the wallpaper.
            float2 d = (float2(resolved) - float2(71.5, 109.0)) / float2(1.8, 3.2);
            float core = 1.0 - smoothstep(0.38, 1.28, dot(d, d));
            color = float3(1.0, 0.63, 0.21) * (core * flicker * smoothstep(0.45, 0.88, color.r));
            return;
        }
        if (worldLights && fragUbo.texScaleRect.x == kMarketAtlas && v.clut == 0x79c0u)
        {
            float2 centre = v.uvBounds.y == 168 ? float2(95.5, 174.5) : float2(175.5, 159.5);
            float2 d = (float2(resolved) - centre) / float2(1.9, 3.2);
            float flame = 1.0 - smoothstep(0.35, 1.32, dot(d, d));
            color = float3(1.0, 0.65, 0.29) * (flame * flicker * smoothstep(0.27, 0.58, pigment.r));
            return;
        }
        if (worldLights && v.clut == 0x78c2u &&
            (hasHearth(fragUbo.texScaleRect.x) || fragUbo.texScaleRect.x == kTableLightsAtlas))
        {
            // The retail fire already has an eight-frame exposure cycle.
            color = wickLight(pigment, wick, float3(1.0, 0.47, 0.12), 0.90);
            return;
        }
        float level = v.clut == 0x78c7u ? flicker : 0.86;
        color = worldLights ? wickLight(pigment, wick, amber, level) : amber * wick * level;
    }
    // Spectral brightmap extraction for textured campfires, braziers, torches, hearths,
    // volcanic magma/lava, chrysm crystals/teleporters/consoles, save diaries,
    // healing springs, and lighthouse beacons (strictly rejects neutral white UI/terrain
    // and flat untextured polygons).
    bool battleArena = fragUbo.texScaleRect.y != 0 && (fragUbo.fragCtrl.z & 8u) != 0u;
    if (!additive && (fragUbo.texScaleRect.y == 0 || battleArena) && v.textureMode != 0u)
    {
        // Bright cloth and hair are receivers. Enemy cores come from an explicit
        // lamp, a pack mask, or an active spell rather than a costume colour.
        if (worldLights && tag > 191.5 && tag < 251.5)
        {
            if (!battleArena)
            {
                color = geneEmitter(v, pageKey, pigment);
                additive = any(color > 0.0);
            }
            return;
        }
        bool mine = fragUbo.texScaleRect.x == kWhelpAtlas;
        bool crystalRoom = (fragUbo.fragCtrl.z & kMaskFlagChrysm) != 0u;
        if (worldLights && tag > 253.5 && (mine || (crystalRoom && !battleArena)))
        {
            float3 crystal = mineCrystal(v, pageKey, pigment, battleArena);
            if (any(crystal > 0.0))
            {
                color = crystal;
                additive = true;
                return;
            }
        }
        if (!transient)
        {
            if (worldLights && tag > 253.5)
            {
                color = paintedEmitter(v, pageKey, pigment);
                if (!any(color > 0.0) && indoor && (fragUbo.fragCtrl.z & kMaskFlagModernLighting) != 0u &&
                    fragUbo.texScaleRect.x != kSanctuaryAtlas)
                    color = indoorArchitecturalEmitter(v, pageKey, pigment);
                additive = any(color > 0.0);
            }
            return;
        }
        float peak = max(color.r, max(color.g, color.b));
        float minC = min(color.r, min(color.g, color.b));
        float chroma = peak - minC;
        float time = float(fragUbo.fragCtrl.w);
        float arenaGain = battleArena ? 0.68 : 1.0;
        float warmThr = battleArena ? 0.29 : 0.25;
        float magmaThr = battleArena ? 0.32 : 0.28;
        float coolThr = battleArena ? 0.34 : 0.30;
        float springThr = battleArena ? 0.32 : 0.28;
        // Warm flame / brazier / torch / hearth / lighthouse beacon signature.
        float warmCore = smoothstep(0.72, 0.95, color.r) * smoothstep(0.22, 0.55, color.g) *
                         smoothstep(0.30, 0.58, color.r - color.b) * smoothstep(0.28, 0.55, chroma);
        // Deep volcanic magma / lava signature with slower molten pulse.
        float magmaCore = smoothstep(0.62, 0.90, color.r) * (1.0 - smoothstep(0.38, 0.58, color.g)) *
                          (1.0 - smoothstep(0.14, 0.28, color.b)) * smoothstep(0.40, 0.68, chroma);
        // Cool chrysm crystal / teleporter / console signature.
        float coolCore = smoothstep(0.68, 0.94, color.b) *
                         smoothstep(0.24, 0.52, color.b - color.r) *
                         smoothstep(0.24, 0.50, chroma);
        // Emerald/teal save diary and healing spring signature.
        float springCore = smoothstep(0.60, 0.88, color.g) *
                           smoothstep(0.18, 0.42, color.g - color.r) *
                           smoothstep(0.22, 0.48, chroma);
        if (warmCore > warmThr)
        {
            float flicker = 0.90 + 0.046 * sin(time * 0.193) + 0.028 * sin(time * 0.431 + 1.3) +
                            0.016 * sin(time * 0.787 + 0.7);
            additive = true;
            float gain = 0.58 * arenaGain;
            color = float3(1.0, 0.48, 0.12) * (warmCore * gain * flicker);
        }
        else if (magmaCore > magmaThr)
        {
            float molten = 0.88 + 0.065 * sin(time * 0.107) + 0.035 * sin(time * 0.241 + 1.9) +
                           0.020 * sin(time * 0.389 + 0.4);
            additive = true;
            float gain = 0.54 * arenaGain;
            color = float3(1.0, 0.30, 0.06) * (magmaCore * gain * molten);
        }
        else if (coolCore > coolThr)
        {
            float shimmer = 0.94 + 0.034 * sin(time * 0.157) + 0.018 * sin(time * 0.347 + 2.0) +
                            0.010 * sin(time * 0.613 + 0.8);
            additive = true;
            float gain = 0.46 * arenaGain;
            color = float3(0.45, 0.82, 1.0) * (coolCore * gain * shimmer);
        }
        else if (springCore > springThr)
        {
            float breathe = 0.92 + 0.044 * sin(time * 0.131) + 0.024 * sin(time * 0.293 + 1.6) +
                            0.012 * sin(time * 0.521 + 0.3);
            additive = true;
            float gain = 0.40 * arenaGain;
            color = float3(0.42, 0.96, 0.68) * (springCore * gain * breathe);
        }
        else if (!battleArena && (fragUbo.fragCtrl.z & 4u) != 0u && chroma > 0.20 && peak > 0.48)
        {
            float emissive = 0.42 * smoothstep(0.48, 0.88, peak) * smoothstep(0.20, 0.48, chroma);
            additive = true;
            color *= emissive;
        }
    }
}
