// Optional desktop probe and disc-free synthetic showcase for tools/preview.py.
#include "compat/psx/gpu/scene.h"
#include "compat/psx/psyq/libgpu.h"
#include "engine/core/json/json.h"
#include "engine/feedback/mechanic_catalog.h"
#include "engine/feedback/visual_feedback.h"
#include "engine/platform/video/shader_hot_reload.h"
#include "engine/platform/video/video.h"
#include "engine/platform/video/visual_fx_system.h"
#include "engine/platform/video/weather_particles.h"
#include "engine/platform/video/widescreen.h"
#include "engine/platform/window/host.h"
#include "engine/settings/options.h"
#include "engine/settings/setting_text.h"
#include "engine/settings/settings_meta.h"
#include "engine/settings/settings_table.h"
#include "sdk/runtime/dev_room.h"
#include "sdk/runtime/feedback.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace
{
using core::json::Writer;
using runtime::FeedbackCueID;
using runtime::SettingType;
namespace gfx = platform::gfx;

void WriteSetting(Writer& out, const runtime::SettingSpec& spec)
{
    out.BeginObject();
    out.Key("id").Value(spec.id);
    out.Key("label").Value(spec.label.empty() ? spec.key : spec.label);
    out.Key("section").Value(runtime::SettingConfigSection(spec));
    out.Key("key").Value(runtime::SettingConfigKey(spec));
    out.Key("group").Value(spec.menu_section.empty() ? spec.section : spec.menu_section);
    out.Key("help").Value(spec.menu_help.empty() ? spec.help : spec.menu_help);
    out.Key("restart").Value(spec.restart_required ||
                             spec.apply_mode == runtime::ApplyMode::Restart);
    out.Key("choices").BeginArray();
    if (spec.type == SettingType::Bool)
    {
        out.BeginArray().Value("false").Value("Off").EndArray();
        out.BeginArray().Value("true").Value("On").EndArray();
    }
    for (const auto& opt : spec.choices)
    {
        out.BeginArray().Value(opt.config_name).Value(opt.label).EndArray();
    }
    out.EndArray();
    if (spec.type == SettingType::IntRange)
    {
        out.Key("range")
            .BeginArray()
            .Value(spec.int_min)
            .Value(spec.int_max)
            .Value(spec.int_step)
            .EndArray();
    }
    if (spec.type == SettingType::FloatRange)
    {
        out.Key("range")
            .BeginArray()
            .Value(spec.float_min)
            .Value(spec.float_max)
            .Value(spec.float_step)
            .EndArray();
    }
    out.EndObject();
}

// Sample the native viewport mapping at one percent intervals, including both visible edges.
void Anchors(Writer& out)
{
    const int saved = gfx::ActiveVisualViewportWidth();
    out.Key("anchors").BeginArray();
    for (const int mode :
         {gfx::kWidescreenModeOff, gfx::kWidescreenMode16x10, gfx::kWidescreenMode16x9,
          gfx::kWidescreenMode21x9, gfx::kWidescreenMode32x9, gfx::kWidescreenModeAuto})
    {
        const int width =
            gfx::ResolveWidescreenLayout({.mode = mode, .drawable_w = 1600, .drawable_h = 400})
                .logical_width;
        gfx::SetActiveVisualViewportWidth(width);
        out.BeginObject().Key("width").Value(width).Key("points").BeginArray();
        for (int i = 0; i <= 100; ++i)
        {
            const int x = (width - 1) * i / 100 - (width - gfx::kWidescreenBaseWidth) / 2;
            const auto mapped = gfx::MapScreenToVisualCoord(static_cast<float>(x), 120.0F);
            out.BeginArray().Value(x).Value(mapped.norm_x).EndArray();
        }
        out.EndArray().EndObject();
    }
    out.EndArray();
    gfx::SetActiveVisualViewportWidth(saved);
}

void Catalog(Writer& out)
{
#if defined(ENHANCED_WITH_SIM) && !defined(NDEBUG)
    out.Key("survey").Value(true);
#endif
    out.Key("settings").BeginArray();
    for (const auto& spec : runtime::SettingsTable())
    {
        WriteSetting(out, spec);
    }
    out.EndArray();
    out.Key("accessibility").BeginArray();
    for (const auto& preset : runtime::AccessibilityPresets())
    {
        out.BeginObject().Key("label").Value(preset.label).Key("values").BeginObject();
        for (const auto& [id, value] : preset.overrides)
        {
            if (const auto* spec = runtime::FindSetting(id))
            {
                out.Key(id);
                if (spec->type == SettingType::Choice)
                {
                    out.Value(runtime::ChoiceConfigName(*spec, value));
                }
                else if (spec->type == SettingType::Bool)
                {
                    out.Value(value != 0 ? "true" : "false");
                }
                else if (spec->type == SettingType::FloatRange)
                {
                    // Accessibility preset gains are in percent, settings use normalized
                    // amplitudes.
                    out.Value(std::to_string(static_cast<float>(value) / 100.0F));
                }
                else
                {
                    out.Value(std::to_string(value));
                }
            }
        }
        out.EndObject().EndObject();
    }
    out.EndArray();
    out.Key("profiles").BeginArray();
    for (std::uint16_t i = 0; i < runtime::kMechanicAbilityCount; ++i)
    {
        const auto& profile = runtime::LookupAbilityVisualProfile(i);
        out.BeginObject();
        out.Key("primary").Value(gfx::ParticleKindName(profile.primary_kind));
        out.Key("secondary").Value(gfx::ParticleKindName(profile.secondary_kind));
        out.Key("start").Value(profile.start_rgb);
        out.Key("end").Value(profile.end_rgb);
        out.Key("tier").Value(static_cast<int>(profile.tier));
        out.Key("unused").Value(profile.family == runtime::MechanicFamily::Placeholder);
        out.EndObject();
    }
    out.EndArray();
    Anchors(out);
    out.Key("auras").BeginArray();
    for (const auto& aura : runtime::kPreviewAuras)
    {
        out.Value(aura.label);
    }
    out.EndArray();
    out.Key("shapes").BeginArray();
    for (std::size_t i = 0; i < gfx::kParticleKindCount; ++i)
    {
        out.Value(gfx::ParticleKindName(static_cast<gfx::ParticleKind>(i)));
    }
    out.EndArray();
}

// A clean settings object keeps the player's paths, account and active mod profile out of previews.
bool Settings(Writer& out, std::span<char*> assignments)
{
    runtime::Settings settings{};
    if (assignments.size() == 1U && std::string_view(assignments.front()) == "--vanilla")
    {
        runtime::ApplyVanillaSettings(settings);
        assignments = {};
    }
    for (const std::string_view text : assignments)
    {
        std::string error;
        if (!runtime::ApplySettingAssignment(settings, text, &error))
        {
            std::fprintf(stderr, "%s\n", error.c_str());
            return false;
        }
    }
    out.Key("values").BeginObject();
    for (const auto& spec : runtime::SettingsTable())
    {
        // The CLI shorthand only has a setter. Its readable state is the underlying speed.
        if (spec.id == "qol.fast_story")
        {
            out.Key(spec.id).Value(
                settings.message_speed == runtime::kInstantMessageSpeed ? "true" : "false");
        }
        else
        {
            out.Key(spec.id).Value(runtime::FormatSettingValue(settings, spec.id));
        }
    }
    out.EndObject();
    return true;
}

constexpr int kWidth = 640;
constexpr int kHeight = 480;
constexpr int kColumns = 4;
constexpr int kFrames = 24;
constexpr int kStride = kColumns * kWidth;
constexpr int kSheetHeight = kFrames / kColumns * kHeight;
constexpr int kFrameStep = 2;
constexpr float kTick = 1.0F / 60.0F;

void BeginCapture(bool animated)
{
    gfx::SetInternalResolution(2U);
    gfx::PresentDisplay();
    gfx::ResetGPUForSoftReset();
    DRAWENV draw{};
    SetDefDrawEnv(&draw, 0, 0, kWidth / 2, kHeight / 2);
    draw.isbg = 1;
    PutDrawEnv(&draw);
    DISPENV display{};
    SetDefDispEnv(&display, 0, 0, kWidth / 2, kHeight / 2);
    PutDispEnv(&display);
    SetDispMask(1);
    DrawSync(0);
    gfx::SetSceneLighting(0, 0, {.diorama_details = animated});
    gfx::SetWeatherVanillaDisabled(false);
    gfx::SetRenderImpulsesEnabled(true);
    gfx::SeedWeatherParticles(4242U);
    gfx::SetActiveVisualViewportWidth(kWidth / 2);
    // Keep the emitted trajectory identical when comparing fixed and changing shapes.
    gfx::SyncVisualFxLightControls({.diorama_details = true});
}

// The sheet contains the actual SDR particle layer. Lights and waves need scene geometry.
bool Film(Writer& out, const char* file, const FieldEnvironment& field, int level, int style)
{
    gfx::ActiveBattleImpactPulse pulse{};
    out.Key("particles").Value(gfx::ActiveParticleCount());
    out.Key("lights").Value(gfx::ActiveRenderLightImpulseCount());
    out.Key("wave").Value(gfx::QueryPeakBattleImpactPulse(pulse));
    std::vector<std::uint8_t> rgb(3 * kStride * kSheetHeight);
    int count = 0;
    for (; count < kFrames &&
           (gfx::ActiveParticleCount() > 0 || (field.combatant_count && level > 0));
         ++count)
    {
        for (int i = 0; i < (count == 0 ? 1 : kFrameStep); ++i)
        {
            if (count > 0 && field.combatant_count)
            {
                const auto tick = static_cast<std::uint64_t>(1 + (count - 1) * kFrameStep + i);
                runtime::EmitSustainedBattleAuras(field, level, tick, style);
            }
            gfx::StepWeatherParticles(kTick);
        }
        using Frame = std::unique_ptr<unsigned char, decltype(&std::free)>;
        Frame frame(gfx::AllocCapturedPresentFrame(kWidth, kHeight), &std::free);
        if (!frame)
        {
            return false;
        }
        for (int y = 0; y < kHeight; ++y)
        {
            const int start =
                (count / kColumns * kHeight + y) * kStride + (count % kColumns) * kWidth;
            std::copy_n(frame.get() + y * kWidth * 3, kWidth * 3, rgb.data() + start * 3);
        }
    }
    out.Key("frames").Value(count).Key("cols").Value(kColumns);
    out.Key("height").Value(kHeight).Key("step").Value(kFrameStep);
    const int rows = std::max(1, (count + kColumns - 1) / kColumns);
    return platform::SaveRgb24PNG(file, rgb, kStride, 0, 0, kStride, rows * kHeight);
}

// Event fields are the domain inputs from the selected action or equipment row.
bool Emit(std::string_view kind, unsigned slot, unsigned power, unsigned mask, bool area, int level,
          int style, FieldEnvironment& field)
{
    if ((kind == "aura" && slot < runtime::kPreviewAuras.size()) ||
        (kind == "crest" && slot < runtime::kMechanicDragonFormCount))
    {
        const runtime::PreviewAura aura =
            kind == "aura"
                ? runtime::kPreviewAuras[slot]
                : runtime::PreviewAura{"", 0, SceneAuraDragonForm, static_cast<std::uint8_t>(slot)};
        field.region = SceneBattle;
        field.combatant_count = 1U;
        field.combatants[0] = {.screen_x = 160,
                               .screen_y = 130,
                               .status_flags = aura.status,
                               .aura_flags =
                                   static_cast<std::uint16_t>(SceneAuraActive | aura.flags),
                               .form_or_stat_hint = aura.hint,
                               .surface = {},
                               .view_z = 0.0F,
                               .slot_id = 1U,
                               .body_height_px = 30U,
                               .clearance_px = 0U,
                               .instance_key = 1U};
        runtime::EmitSustainedBattleAuras(field, level, 0U, style);
        return true;
    }
    if (kind == "shape" && slot < gfx::kParticleKindCount)
    {
        // A magnified glyph keeps its authored proportions and first matching spell pigment.
        gfx::ParticleEmitParams sample{.kind = static_cast<gfx::ParticleKind>(slot),
                                       .count = 1U,
                                       .spread_x = 0.0F,
                                       .spread_y = 0.0F,
                                       .speed = 0.0F,
                                       .size = 7.0F,
                                       .life_sec = 0.8F,
                                       .animated_lifetime = true};
        for (std::uint16_t i = 0; i < runtime::kMechanicAbilityCount; ++i)
        {
            const auto& ink = runtime::LookupAbilityVisualProfile(i);
            if (ink.primary_kind == sample.kind &&
                ink.family != runtime::MechanicFamily::Placeholder)
            {
                sample.color_rgb = ink.start_rgb;
                sample.end_color_rgb = ink.end_rgb;
                break;
            }
        }
        return gfx::EmitParticles(sample) != 0;
    }
    if ((kind == "cast" || kind == "impact") &&
        (slot >= runtime::kMechanicAbilityCount ||
         runtime::LookupAbilityVisualProfile(static_cast<std::uint16_t>(slot)).family ==
             runtime::MechanicFamily::Placeholder))
    {
        return false;
    }
    runtime::FeedbackEvent ev{};
    ev.actor_slot = 1;
    ev.origin_x = 102;
    ev.origin_y = 120;
    ev.screen_x = 200;
    ev.screen_y = 120;
    ev.damage_ratio = 0.37F;
    ev.element_mask = static_cast<std::uint16_t>(mask);
    ev.power = static_cast<std::uint8_t>(power);
    ev.aoe = area;
    if (kind == "cue" && slot < static_cast<unsigned>(FeedbackCueID::Count))
    {
        ev.cue = static_cast<FeedbackCueID>(slot);
        if (ev.cue == FeedbackCueID::SuperComboStep)
        {
            ev.combo_step = 3U;
            ev.spell_id = 3U;
        }
    }
    else if ((kind == "gene" && slot < runtime::kMechanicGeneCount) ||
             (kind == "form" && slot < runtime::kMechanicDragonFormCount))
    {
        ev.cue = FeedbackCueID::DragonShift;
        ev.form_genes = kind == "form" ? slot : (1U << 8U) | (slot << 16U);
    }
    else if (kind == "weapon")
    {
        ev.cue = FeedbackCueID::OutgoingHit;
    }
    else if (kind == "ap")
    {
        ev.cue = FeedbackCueID::Heal;
        ev.status_mask = 2;
        ev.intensity = 0.85F;
    }
    else if (kind == "cast" || kind == "impact" || kind == "heal" || kind == "status" ||
             kind == "revive")
    {
        ev.spell_id = static_cast<std::uint16_t>(slot);
        ev.cue = FeedbackCueID::SpellImpact;
        if (kind == "cast")
        {
            ev.cue = FeedbackCueID::SpellCast;
        }
        if (kind == "heal")
        {
            ev.cue = FeedbackCueID::Heal;
        }
        if (kind == "revive")
        {
            ev.cue = FeedbackCueID::Revive;
        }
        if (kind == "status")
        {
            ev.cue = FeedbackCueID::StatusInflict;
            ev.status_mask = static_cast<std::uint16_t>(slot);
        }
    }
    else
    {
        return false;
    }
    runtime::DispatchVisualFeedbackEvent(ev, level, level, style);
    return true;
}

bool Effect(Writer& out, std::span<char*> args)
{
    // file kind slot power mask area density animation style
    std::array<unsigned, 7> values{};
    constexpr std::array limits{255U, 255U, 65535U, 1U, 3U, 1U, 3U};
    if (args.size() != 2U + values.size())
    {
        return false;
    }
    for (std::size_t i = 0; i < values.size(); ++i)
    {
        const std::string_view v = args[i + 2U];
        const auto result = std::from_chars(v.data(), v.data() + v.size(), values[i]);
        if (result.ec != std::errc{} || result.ptr != v.data() + v.size() || values[i] > limits[i])
        {
            return false;
        }
    }
    const auto [slot, power, mask, area, level, animated, style] = values;
    gfx::RegisterPostFilters();
    gfx::RegisterTextureUpscaler();
    platform::SetHeadlessMode(true);
    platform::SetPreferredRenderer(platform::RendererMode::Vulkan);
    if (!platform::InitHostPlatform())
    {
        return false;
    }
    bool ok = false;
    if (!gfx::SoftwareRendering())
    {
        BeginCapture(animated != 0U);
        FieldEnvironment field{};
        const int intensity = static_cast<int>(level);
        const int aura = static_cast<int>(style);
        ok = Emit(args[1], slot, power, mask, area != 0U, intensity, aura, field) &&
             Film(out, args[0], field, intensity, aura);
    }
    platform::ShutdownPlatform();
    return ok;
}

constexpr int kShowcaseLogicalW = 320;
constexpr int kShowcaseLogicalH = 240;
constexpr std::uint32_t kShowcaseSeed = 4242U;
constexpr std::array<std::string_view, 6> kShowcaseScenes = {
    "lighting", "shadows", "water", "occlusion", "wind", "particles",
};

struct ShowcaseConfig
{
    std::string scene = "all";
    std::filesystem::path out_dir;
    std::string preset = "diorama";
    int width = 1280;
    int height = 720;
    std::filesystem::path shader_dir;
};

struct ShowcaseOwnerBinding
{
    const void* packet = nullptr;
    std::uint64_t id = 0U;
    std::array<std::int16_t, 2> feet{};
    bool raised = false;
    std::uint8_t battle_role = 0U;
};

struct ShowcaseState
{
    std::array<std::uint8_t, 65536> prim_pool{};
    std::size_t prim_used = 0U;
    FieldEnvironment field{};
    std::array<ShowcaseOwnerBinding, 16> owners{};
    std::size_t owner_count = 0U;

    void Reset() noexcept
    {
        prim_used = 0U;
        field = {};
        owner_count = 0U;
    }

    template <typename T> T* AllocPrim()
    {
        constexpr std::size_t kAlign = alignof(std::max_align_t);
        const std::size_t start = (prim_used + (kAlign - 1U)) & ~(kAlign - 1U);
        if (start + sizeof(T) > prim_pool.size())
        {
            std::abort();
        }
        prim_used = start + sizeof(T);
        return new (prim_pool.data() + start) T();
    }

    void BindOwner(const void* packet, std::uint64_t id, std::int16_t foot_x, std::int16_t foot_y,
                   bool raised = false, std::uint8_t battle_role = 0U)
    {
        if (owner_count < owners.size())
        {
            owners[owner_count++] = {.packet = packet,
                                     .id = id,
                                     .feet = {foot_x, foot_y},
                                     .raised = raised,
                                     .battle_role = battle_role};
        }
    }
};

ShowcaseState g_showcase{};

std::uint64_t ShowcaseOwnerLookup(const void* packet, const std::int16_t** anchor) noexcept
{
    for (std::size_t i = 0; i < g_showcase.owner_count; ++i)
    {
        if (g_showcase.owners[i].packet == packet)
        {
            if (anchor != nullptr)
            {
                *anchor = g_showcase.owners[i].feet.data();
            }
            return g_showcase.owners[i].id;
        }
    }
    return 0U;
}

bool ShowcaseRaisedLookup(std::uint64_t id) noexcept
{
    for (std::size_t i = 0; i < g_showcase.owner_count; ++i)
    {
        if (g_showcase.owners[i].id == id)
        {
            return g_showcase.owners[i].raised;
        }
    }
    return false;
}

std::uint8_t ShowcaseBattleRoleLookup(std::uint64_t id) noexcept
{
    for (std::size_t i = 0; i < g_showcase.owner_count; ++i)
    {
        if (g_showcase.owners[i].id == id)
        {
            return g_showcase.owners[i].battle_role;
        }
    }
    return 0U;
}

const void* ShowcaseWorldEnd(const void* root, FieldEnvironment* out_field) noexcept
{
    if (out_field != nullptr)
    {
        *out_field = g_showcase.field;
    }
    return static_cast<const OT_TYPE*>(root) - 1;
}

const void* AddTile(OT_TYPE* layer, int x, int y, int w, int h, std::array<std::uint8_t, 3> rgb,
                    bool semi = false)
{
    auto* t = g_showcase.AllocPrim<TILE>();
    SetTile(t);
    SetSemiTrans(t, semi ? 1 : 0);
    setRGB0(t, rgb[0], rgb[1], rgb[2]);
    setXY0(t, static_cast<std::int16_t>(x), static_cast<std::int16_t>(y));
    setWH(t, static_cast<std::int16_t>(w), static_cast<std::int16_t>(h));
    AddPrim(layer, t);
    return &t->r0;
}

const void* AddGradQuad(OT_TYPE* layer, int x0, int y0, int x1, int y1,
                        std::array<std::uint8_t, 3> top, std::array<std::uint8_t, 3> bot,
                        bool semi = false)
{
    auto* q = g_showcase.AllocPrim<POLY_G4>();
    SetPolyG4(q);
    SetSemiTrans(q, semi ? 1 : 0);
    setRGB0(q, top[0], top[1], top[2]);
    setRGB1(q, top[0], top[1], top[2]);
    setRGB2(q, bot[0], bot[1], bot[2]);
    setRGB3(q, bot[0], bot[1], bot[2]);
    setXY4(q, static_cast<std::int16_t>(x0), static_cast<std::int16_t>(y0),
           static_cast<std::int16_t>(x1), static_cast<std::int16_t>(y0),
           static_cast<std::int16_t>(x0), static_cast<std::int16_t>(y1),
           static_cast<std::int16_t>(x1), static_cast<std::int16_t>(y1));
    AddPrim(layer, q);
    return &q->r0;
}

// Procedural 4bpp character emblem texture in VRAM (zero retail assets).
void UploadProceduralActorTexture(std::uint16_t& clut, std::uint16_t& tpage)
{
    constexpr std::uint16_t kStp = 0x8000U;
    const auto rgb555 = [](unsigned r, unsigned g, unsigned b) -> std::uint16_t
    { return static_cast<std::uint16_t>(kStp | ((b & 31U) << 10U) | ((g & 31U) << 5U) | (r & 31U)); };
    std::array<std::uint16_t, 16> palette{};
    palette[0] = 0U;
    palette[1] = rgb555(7, 13, 27);  // cloak blue
    palette[2] = rgb555(28, 22, 16); // warm skin/trim
    palette[3] = rgb555(30, 26, 12); // gold crest
    palette[4] = rgb555(20, 8, 10);  // crimson accent
    RECT clut_rect{0, 480, 16, 1};
    LoadImage(&clut_rect, reinterpret_cast<std::uint32_t*>(palette.data()));
    clut = getClut(0, 480);

    std::array<std::uint16_t, 32 * 8> tex{};
    for (int y = 0; y < 32; ++y)
    {
        for (int word_x = 0; word_x < 8; ++word_x)
        {
            std::uint16_t packed = 0U;
            for (int nib = 0; nib < 4; ++nib)
            {
                const int px = (word_x * 4) + nib;
                unsigned idx = 0U;
                const bool head = y >= 2 && y <= 10 && px >= 10 && px <= 21;
                const bool torso = y >= 11 && y <= 25 && px >= 7 && px <= 24;
                const bool legs = y >= 26 && y <= 31 && ((px >= 9 && px <= 14) || (px >= 17 && px <= 22));
                if (head)
                {
                    idx = (y >= 4 && y <= 8 && px >= 12 && px <= 19) ? 2U : 1U;
                }
                else if (torso)
                {
                    idx = (px >= 14 && px <= 17 && y >= 14 && y <= 20) ? 3U
                          : ((y == 11 || y == 24) ? 4U : 1U);
                }
                else if (legs)
                {
                    idx = 1U;
                }
                packed = static_cast<std::uint16_t>(packed | (idx << static_cast<unsigned>(nib * 4)));
            }
            tex[static_cast<std::size_t>((y * 8) + word_x)] = packed;
        }
    }
    RECT tex_rect{320, 0, 8, 32};
    LoadImage(&tex_rect, reinterpret_cast<std::uint32_t*>(tex.data()));
    tpage = getTPage(0, 0, 320, 0);
    DrawSync(0);
}

const void* AddTexturedActor(OT_TYPE* layer, int x, int y, int w, int h, std::uint16_t clut,
                             std::uint16_t tpage)
{
    auto* q = g_showcase.AllocPrim<POLY_FT4>();
    SetPolyFT4(q);
    setRGB0(q, 128, 128, 128);
    setXY4(q, static_cast<std::int16_t>(x), static_cast<std::int16_t>(y),
           static_cast<std::int16_t>(x + w), static_cast<std::int16_t>(y),
           static_cast<std::int16_t>(x), static_cast<std::int16_t>(y + h),
           static_cast<std::int16_t>(x + w), static_cast<std::int16_t>(y + h));
    setUV4(q, 0, 0, 31, 0, 0, 31, 31, 31);
    q->clut = clut;
    q->tpage = tpage;
    AddPrim(layer, q);
    return &q->r0;
}

bool ResolveShowcasePreset(std::string_view preset, runtime::Settings& out_settings)
{
    out_settings = {};
    if (preset == "vanilla")
    {
        runtime::ApplyVanillaSettings(out_settings);
        out_settings.internal_res = 1U;
        out_settings.battle_occlusion_reveal = 0;
        return true;
    }
    std::string error;
    if (preset == "enhanced")
    {
        out_settings.internal_res = 2U;
        return runtime::ApplySettingAssignment(out_settings, "video.scene_preset=hd2d", &error);
    }
    if (preset == "diorama")
    {
        out_settings.internal_res = 2U;
        return runtime::ApplySettingAssignment(out_settings, "video.scene_preset=diorama", &error);
    }
    return false;
}

void ApplyShowcaseVideoState(const runtime::Settings& s)
{
    const auto scale = std::max(1U, static_cast<unsigned>(s.internal_res));
    gfx::SetInternalResolution(scale);
    gfx::SetAspectMode(static_cast<int>(gfx::AspectMode::Stretch));
    gfx::SetWidescreenExtraCols(0);
    gfx::SetActiveVisualViewportWidth(kShowcaseLogicalW);
    gfx::SetOutputFilter(s.present_shader);
    gfx::SetPostAaMode(s.post_aa_mode);
    gfx::SetDisplayEffect(s.display_effect);
    gfx::SetPresentLinearFilter(s.linear_filter);
    gfx::SetAntiAliasMode(s.aa_mode);
    gfx::SetDitherMode(s.dither_mode);
    gfx::SetColor24Bit(s.color_24bit);
    gfx::SetChromaSmoothing(s.chroma_smooth);
    gfx::SetGlowColors(s.glow_colors);
    psx::SetWorldMapDepthCulling(s.diorama_details || s.radiance_cascades > 0 || s.soft_shadows > 0);
    gfx::SetSceneLighting(s.radiance_cascades, s.soft_shadows,
                          {.light_intensity = s.light_intensity,
                           .base_light = s.base_light,
                           .light_reach = s.light_reach,
                           .shadow_strength = s.shadow_strength,
                           .ambient_occlusion = s.ambient_occlusion,
                           .rim_lighting = s.rim_lighting,
                           .radiance_all_lighting = s.radiance_all_lighting,
                           .contact_shadows = s.contact_shadows,
                           .hide_painted_shadows = s.hide_painted_shadows,
                           .pbr_micro_relief = s.pbr_micro_relief,
                           .spell_impact_fx = s.spell_impact_fx,
                           .pbr_shading = s.pbr_shading,
                           .battle_modern_fx = s.battle_modern_fx,
                           .experimental_pbr_mode = s.experimental_pbr_mode,
                           .experimental_shadow_mode = s.experimental_shadow_mode,
                           .experimental_spell_aura_mode = s.experimental_spell_aura_mode,
                           .modern_shadows = s.modern_shadows,
                           .modern_lighting = s.modern_lighting,
                           .diorama_details = s.diorama_details,
                           .wide_boss_framing = s.wide_boss_framing,
                           .reduced_motion = s.reduced_motion,
                           .impact_motion = false});
    gfx::SetFieldEffects({.ambient_particles = s.ambient_particles,
                          .water_effects = s.water_effects,
                          .day_night_cycle = s.day_night_cycle,
                          .weather = s.weather,
                          .color_grade = s.color_grade,
                          .scene_detail = s.scene_detail,
                          .depth_fog = s.depth_fog,
                          .surface_sheen = s.surface_sheen,
                          .spell_particles = s.spell_particles,
                          .combat_particles = s.combat_particles,
                          .status_aura_fx = s.status_aura_fx});
    gfx::SetPostEffects({.bloom = s.bloom,
                         .depth_of_field = s.depth_of_field,
                         .cas_sharpness = s.cas_sharpness});
    gfx::SetBattleOcclusionReveal(
        static_cast<gfx::BattleOcclusionMode>(s.battle_occlusion_reveal));
    gfx::SetWeatherVanillaDisabled(false);
    gfx::SetRenderImpulsesEnabled(true);
}

void BeginShowcaseFrame(const runtime::Settings& settings)
{
    g_showcase.Reset();
    gfx::ClearParticles();
    gfx::ClearBattleImpactPulses();
    gfx::SeedWeatherParticles(kShowcaseSeed);
    gfx::ResetGPUForSoftReset();
    ApplyShowcaseVideoState(settings);
    DRAWENV draw{};
    SetDefDrawEnv(&draw, 0, 0, kShowcaseLogicalW, kShowcaseLogicalH);
    draw.isbg = 1;
    PutDrawEnv(&draw);
    DISPENV disp{};
    SetDefDispEnv(&disp, 0, 0, kShowcaseLogicalW, kShowcaseLogicalH);
    PutDispEnv(&disp);
    SetDispMask(1);
}

void SubmitFieldOt(std::array<std::uint64_t, 2>& layers)
{
    psx::SetOrderingTableWorldEnd(&ShowcaseWorldEnd);
    psx::SetPrimitiveOwner(&ShowcaseOwnerLookup,
                           {.raised = &ShowcaseRaisedLookup,
                            .battle_role = &ShowcaseBattleRoleLookup});
    DrawOTag(&layers[1]);
    psx::SetPrimitiveOwner(nullptr, {});
    psx::SetOrderingTableWorldEnd(nullptr);
    DrawSync(0);
}

void RenderShowcaseLighting(const runtime::Settings& settings, bool vanilla)
{
    BeginShowcaseFrame(settings);
    g_showcase.field.region = SceneMine;
    g_showcase.field.frame = 48U;

    std::array<std::uint64_t, 2> layers{};
    ClearOTagR(layers.data(), static_cast<int>(layers.size()));
    std::uint16_t clut = 0U;
    std::uint16_t tpage = 0U;
    UploadProceduralActorTexture(clut, tpage);

    // Foreground additive lantern and crystal emitters + central occluder column.
    AddTile(&layers[1], 72, 92, 16, 16, {245, 132, 32}, true);
    AddTile(&layers[1], 232, 86, 16, 16, {48, 196, 245}, true);
    const void* pillar = AddTile(&layers[1], 144, 24, 18, 192, {18, 20, 28}, false);
    g_showcase.BindOwner(pillar, 2U, 153, 216, true, 0U);
    const void* actor = AddTexturedActor(&layers[1], 178, 108, 32, 40, clut, tpage);
    g_showcase.BindOwner(actor, 1U, 194, 148, false, 0U);
    // Stone floor tiles and cavern backdrop.
    for (int col = 0; col < 10; ++col)
    {
        const auto shade = static_cast<std::uint8_t>((col % 2 == 0) ? 44 : 52);
        AddTile(&layers[1], col * 32, 144, 32, 96, {shade, static_cast<std::uint8_t>(shade + 4),
                                                    static_cast<std::uint8_t>(shade + 12)});
    }
    AddGradQuad(&layers[1], 0, 0, kShowcaseLogicalW, 144, {22, 26, 40}, {42, 46, 62});
    auto* mode = g_showcase.AllocPrim<DR_MODE>();
    SetDrawMode(mode, 0, 0, getTPage(0, 1, 0, 0), nullptr);
    AddPrim(&layers[1], mode);
    if (!vanilla)
    {
        gfx::SyncVisualFxLightControls({.diorama_details = settings.diorama_details});
    }
    SubmitFieldOt(layers);
}

void RenderShowcaseShadows(const runtime::Settings& settings, bool vanilla)
{
    runtime::Settings cfg = settings;
    if (!vanilla)
    {
        cfg.day_night_cycle = 7; // Golden hour directional sun
        cfg.soft_shadows = std::max(cfg.soft_shadows, 2);
        cfg.contact_shadows = std::max(cfg.contact_shadows, 2);
    }
    BeginShowcaseFrame(cfg);
    g_showcase.field.region = SceneRoad;
    g_showcase.field.frame = 64U;

    std::array<std::uint64_t, 2> layers{};
    ClearOTagR(layers.data(), static_cast<int>(layers.size()));
    std::uint16_t clut = 0U;
    std::uint16_t tpage = 0U;
    UploadProceduralActorTexture(clut, tpage);

    const void* actor_a = AddTexturedActor(&layers[1], 96, 108, 32, 40, clut, tpage);
    g_showcase.BindOwner(actor_a, 1U, 112, 148, false, 0U);
    const void* actor_b = AddTexturedActor(&layers[1], 192, 102, 32, 40, clut, tpage);
    g_showcase.BindOwner(actor_b, 2U, 208, 142, false, 0U);
    const void* obelisk = AddTile(&layers[1], 150, 74, 20, 76, {128, 118, 104}, false);
    g_showcase.BindOwner(obelisk, 3U, 160, 150, true, 0U);
    AddGradQuad(&layers[1], 0, 128, kShowcaseLogicalW, kShowcaseLogicalH, {158, 144, 116},
                {112, 102, 82});
    AddGradQuad(&layers[1], 0, 0, kShowcaseLogicalW, 128, {92, 138, 198}, {178, 196, 214});
    SubmitFieldOt(layers);
}

void RenderShowcaseWater(const runtime::Settings& settings, bool vanilla)
{
    runtime::Settings cfg = settings;
    if (!vanilla)
    {
        cfg.water_effects = std::max(cfg.water_effects, 2);
        cfg.surface_sheen = std::max(cfg.surface_sheen, 1);
    }
    BeginShowcaseFrame(cfg);
    g_showcase.field.region = SceneWater;
    g_showcase.field.frame = 64U;

    std::array<std::uint64_t, 2> layers{};
    ClearOTagR(layers.data(), static_cast<int>(layers.size()));
    std::uint16_t clut = 0U;
    std::uint16_t tpage = 0U;
    UploadProceduralActorTexture(clut, tpage);

    const void* actor = AddTexturedActor(&layers[1], 220, 62, 32, 40, clut, tpage);
    g_showcase.BindOwner(actor, 1U, 236, 102, false, 0U);
    // Raised pier/hull stays isolated from the water ripple/caustic pass.
    const void* pier = AddTile(&layers[1], 204, 88, 76, 38, {118, 88, 62}, false);
    g_showcase.BindOwner(pier, 2U, 242, 126, true, 0U);
    // Shoreline stone bank and deep cerulean water surface.
    AddGradQuad(&layers[1], 0, 192, kShowcaseLogicalW, kShowcaseLogicalH, {132, 122, 98},
                {96, 88, 72});
    AddGradQuad(&layers[1], 0, 48, kShowcaseLogicalW, 192, {34, 88, 142}, {26, 72, 126});
    AddGradQuad(&layers[1], 0, 0, kShowcaseLogicalW, 48, {110, 162, 214}, {168, 206, 232});
    SubmitFieldOt(layers);
}

void RenderShowcaseOcclusion(const runtime::Settings& settings, bool vanilla)
{
    runtime::Settings cfg = settings;
    if (!vanilla)
    {
        cfg.battle_occlusion_reveal =
            settings.diorama_details ? static_cast<int>(gfx::BattleOcclusionMode::Translucent)
                                     : static_cast<int>(gfx::BattleOcclusionMode::Silhouette);
    }
    BeginShowcaseFrame(cfg);
    g_showcase.field.region = SceneBattle;
    g_showcase.field.frame = 32U;

    std::uint16_t clut = 0U;
    std::uint16_t tpage = 0U;
    UploadProceduralActorTexture(clut, tpage);

    std::array<std::uint64_t, 2> layers{};
    ClearOTagR(layers.data(), static_cast<int>(layers.size()));
    // Foreground battle occluder polygon overlapping both a party member (left) and enemy (right).
    auto* pillar = g_showcase.AllocPrim<POLY_F4>();
    SetPolyF4(pillar);
    setRGB0(pillar, 76, 80, 96);
    setXY4(pillar, 114, 62, 198, 62, 114, 184, 198, 184);
    AddPrim(&layers[1], pillar);
    const void* enemy_actor = AddTexturedActor(&layers[1], 178, 102, 36, 44, clut, tpage);
    g_showcase.BindOwner(enemy_actor, 2U, 196, 146, false, 2U);
    const void* party_actor = AddTexturedActor(&layers[1], 96, 102, 36, 44, clut, tpage);
    g_showcase.BindOwner(party_actor, 1U, 114, 146, false, 1U);
    const void* clear_actor = AddTexturedActor(&layers[1], 244, 102, 36, 44, clut, tpage);
    g_showcase.BindOwner(clear_actor, 3U, 262, 146, false, 1U);
    AddGradQuad(&layers[1], 0, 136, kShowcaseLogicalW, kShowcaseLogicalH, {78, 86, 64},
                {48, 56, 42});
    AddGradQuad(&layers[1], 0, 0, kShowcaseLogicalW, 136, {34, 42, 76}, {68, 78, 112});
    SubmitFieldOt(layers);
}

void RenderShowcaseWind(const runtime::Settings& settings, bool vanilla)
{
    runtime::Settings cfg = settings;
    if (!vanilla)
    {
        cfg.weather = 2;
        cfg.ambient_particles = std::max(cfg.ambient_particles, 2);
    }
    BeginShowcaseFrame(cfg);
    g_showcase.field.region = SceneRoad;
    g_showcase.field.frame = 96U;

    std::array<std::uint64_t, 2> layers{};
    ClearOTagR(layers.data(), static_cast<int>(layers.size()));
    std::uint16_t clut = 0U;
    std::uint16_t tpage = 0U;
    UploadProceduralActorTexture(clut, tpage);

    const void* actor = AddTexturedActor(&layers[1], 144, 112, 32, 40, clut, tpage);
    g_showcase.BindOwner(actor, 1U, 160, 152, false, 0U);
    const void* post = AddTile(&layers[1], 68, 92, 12, 68, {92, 72, 52}, false);
    g_showcase.BindOwner(post, 2U, 74, 160, true, 0U);
    AddGradQuad(&layers[1], 0, 124, kShowcaseLogicalW, kShowcaseLogicalH, {64, 112, 58},
                {42, 78, 42});
    AddGradQuad(&layers[1], 0, 0, kShowcaseLogicalW, 124, {74, 108, 152}, {132, 156, 184});
    SubmitFieldOt(layers);

    if (!vanilla)
    {
        gfx::ParticleEmitParams leaves{.kind = gfx::ParticleKind::LeafPetal,
                                       .count = 48U,
                                       .origin_x = 0.25F,
                                       .origin_y = 0.40F,
                                       .spread_x = 0.45F,
                                       .spread_y = 0.35F,
                                       .speed = 0.22F,
                                       .size = 3.5F,
                                       .life_sec = 2.0F,
                                       .color_rgb = 0x9AD96CU,
                                       .end_color_rgb = 0xD8E884U,
                                       .animated_lifetime = true};
        (void)gfx::EmitParticles(leaves);
        for (int step = 0; step < 18; ++step)
        {
            gfx::StepWeatherParticles(kTick);
        }
    }
}

void RenderShowcaseParticles(const runtime::Settings& settings, bool vanilla)
{
    runtime::Settings cfg = settings;
    if (!vanilla)
    {
        cfg.spell_particles = std::max(cfg.spell_particles, 2);
        cfg.combat_particles = std::max(cfg.combat_particles, 2);
        cfg.status_aura_fx = std::max(cfg.status_aura_fx, 2);
        cfg.spell_impact_fx = std::max(cfg.spell_impact_fx, 2);
        cfg.battle_modern_fx = std::max(cfg.battle_modern_fx, 2);
    }
    BeginShowcaseFrame(cfg);
    g_showcase.field.region = SceneBattle;
    g_showcase.field.frame = 120U;
    g_showcase.field.combatant_count = 1U;
    g_showcase.field.combatants[0] = {.screen_x = 204,
                                      .screen_y = 132,
                                      .status_flags = 0U,
                                      .aura_flags = static_cast<std::uint16_t>(
                                          SceneAuraActive | SceneAuraDragonForm),
                                      .form_or_stat_hint = 1U,
                                      .surface = {},
                                      .view_z = 0.0F,
                                      .slot_id = 1U,
                                      .body_height_px = 30U,
                                      .clearance_px = 0U,
                                      .instance_key = 1U};

    std::array<std::uint64_t, 2> layers{};
    ClearOTagR(layers.data(), static_cast<int>(layers.size()));
    std::uint16_t clut = 0U;
    std::uint16_t tpage = 0U;
    UploadProceduralActorTexture(clut, tpage);

    const void* caster = AddTexturedActor(&layers[1], 84, 108, 32, 40, clut, tpage);
    g_showcase.BindOwner(caster, 1U, 100, 148, false, 2U);
    const void* target = AddTexturedActor(&layers[1], 188, 104, 32, 40, clut, tpage);
    g_showcase.BindOwner(target, 2U, 204, 144, false, 1U);
    AddGradQuad(&layers[1], 0, 132, kShowcaseLogicalW, kShowcaseLogicalH, {58, 52, 74},
                {34, 30, 48});
    AddGradQuad(&layers[1], 0, 0, kShowcaseLogicalW, 132, {20, 22, 44}, {44, 36, 68});
    SubmitFieldOt(layers);

    if (!vanilla)
    {
        gfx::ParticleEmitParams ring{.kind = gfx::ParticleKind::ImpactRing,
                                     .count = 6U,
                                     .origin_x = 0.64F,
                                     .origin_y = 0.50F,
                                     .spread_x = 0.03F,
                                     .spread_y = 0.03F,
                                     .speed = 0.06F,
                                     .size = 6.0F,
                                     .life_sec = 0.9F,
                                     .color_rgb = 0xFFD060U,
                                     .end_color_rgb = 0xFF4818U,
                                     .animated_lifetime = true};
        gfx::ParticleEmitParams cinders{.kind = gfx::ParticleKind::FlameCinder,
                                        .count = 56U,
                                        .origin_x = 0.64F,
                                        .origin_y = 0.50F,
                                        .spread_x = 0.14F,
                                        .spread_y = 0.14F,
                                        .speed = 0.24F,
                                        .size = 4.0F,
                                        .life_sec = 1.2F,
                                        .color_rgb = 0xFFE070U,
                                        .end_color_rgb = 0xE03010U,
                                        .animated_lifetime = true};
        gfx::ParticleEmitParams sparks{.kind = gfx::ParticleKind::StarGlimmer,
                                       .count = 24U,
                                       .origin_x = 0.31F,
                                       .origin_y = 0.50F,
                                       .spread_x = 0.08F,
                                       .spread_y = 0.10F,
                                       .speed = 0.12F,
                                       .size = 3.5F,
                                       .life_sec = 1.1F,
                                       .color_rgb = 0x70D8FFU,
                                       .end_color_rgb = 0xFFFFFFU,
                                       .animated_lifetime = true};
        (void)gfx::EmitParticles(ring);
        (void)gfx::EmitParticles(cinders);
        (void)gfx::EmitParticles(sparks);
        gfx::TriggerBattleImpactPulse({.screen_x = 204.0F,
                                       .screen_y = 122.0F,
                                       .intensity = 0.9F,
                                       .radius = 56.0F,
                                       .duration_sec = 0.40F,
                                       .color_rgb = 0xFF9030U,
                                       .shockwave = true});
        runtime::EmitSustainedBattleAuras(g_showcase.field, 2, 0U, 1);
        for (int step = 0; step < 8; ++step)
        {
            runtime::EmitSustainedBattleAuras(g_showcase.field, 2,
                                              static_cast<std::uint64_t>(step + 1), 1);
            gfx::StepWeatherParticles(kTick);
        }
    }
}

bool ParsePositiveInt(std::string_view text, int min_v, int max_v, int& out_value)
{
    int parsed = 0;
    const auto result = std::from_chars(text.data(), text.data() + text.size(), parsed);
    if (result.ec != std::errc{} || result.ptr != text.data() + text.size() || parsed < min_v ||
        parsed > max_v)
    {
        return false;
    }
    out_value = parsed;
    return true;
}

bool ParseShowcaseArgs(std::span<char*> args, ShowcaseConfig& cfg)
{
    for (std::size_t i = 0; i < args.size(); ++i)
    {
        const std::string_view flag = args[i];
        const auto next = [&]() -> std::string_view
        {
            if (i + 1U >= args.size())
            {
                return {};
            }
            return args[++i];
        };
        if (flag == "--scene")
        {
            cfg.scene = std::string(next());
        }
        else if (flag == "--out")
        {
            cfg.out_dir = std::filesystem::path(next());
        }
        else if (flag == "--preset")
        {
            cfg.preset = std::string(next());
        }
        else if (flag == "--width")
        {
            if (!ParsePositiveInt(next(), 64, 3840, cfg.width))
            {
                return false;
            }
        }
        else if (flag == "--height")
        {
            if (!ParsePositiveInt(next(), 64, 2160, cfg.height))
            {
                return false;
            }
        }
        else if (flag == "--shader-dir")
        {
            cfg.shader_dir = std::filesystem::path(next());
        }
        else
        {
            std::fprintf(stderr, "Unknown --synthetic-showcase argument: %.*s\n",
                         static_cast<int>(flag.size()), flag.data());
            return false;
        }
    }
    if (cfg.out_dir.empty())
    {
        std::fprintf(stderr, "--synthetic-showcase requires --out <dir>\n");
        return false;
    }
    const bool valid_scene =
        cfg.scene == "all" ||
        std::ranges::find(kShowcaseScenes, cfg.scene) != kShowcaseScenes.end();
    if (!valid_scene)
    {
        std::fprintf(stderr, "Unknown --scene value: %s\n", cfg.scene.c_str());
        return false;
    }
    return true;
}

bool SyntheticShowcase(Writer& out, std::span<char*> args)
{
    ShowcaseConfig cfg{};
    if (!ParseShowcaseArgs(args, cfg))
    {
        return false;
    }
    runtime::Settings settings{};
    if (!ResolveShowcasePreset(cfg.preset, settings))
    {
        std::fprintf(stderr, "Unknown --preset value: %s\n", cfg.preset.c_str());
        return false;
    }
    std::error_code ec;
    std::filesystem::create_directories(cfg.out_dir, ec);
    if (ec)
    {
        std::fprintf(stderr, "Failed to create output directory %s: %s\n",
                     cfg.out_dir.string().c_str(), ec.message().c_str());
        return false;
    }

    gfx::RegisterPostFilters();
    gfx::RegisterTextureUpscaler();
    if (!cfg.shader_dir.empty())
    {
        gfx::SetShaderOverrideDirectory(cfg.shader_dir);
    }
    platform::SetHeadlessMode(true);
    platform::SetPreferredRenderer(platform::RendererMode::Vulkan);
    if (!platform::InitHostPlatform())
    {
        return false;
    }

    bool ok = false;
    if (!gfx::SoftwareRendering())
    {
        ok = true;
        const bool vanilla = cfg.preset == "vanilla";
        out.Key("preset").Value(cfg.preset);
        out.Key("width").Value(cfg.width);
        out.Key("height").Value(cfg.height);
        out.Key("scenes").BeginArray();
        for (const std::string_view name : kShowcaseScenes)
        {
            if (cfg.scene != "all" && cfg.scene != name)
            {
                continue;
            }
            const auto t0 = std::chrono::steady_clock::now();
            if (name == "lighting")
            {
                RenderShowcaseLighting(settings, vanilla);
            }
            else if (name == "shadows")
            {
                RenderShowcaseShadows(settings, vanilla);
            }
            else if (name == "water")
            {
                RenderShowcaseWater(settings, vanilla);
            }
            else if (name == "occlusion")
            {
                RenderShowcaseOcclusion(settings, vanilla);
            }
            else if (name == "wind")
            {
                RenderShowcaseWind(settings, vanilla);
            }
            else if (name == "particles")
            {
                RenderShowcaseParticles(settings, vanilla);
            }

            using Frame = std::unique_ptr<unsigned char, decltype(&std::free)>;
            Frame frame(gfx::AllocCapturedPresentFrame(cfg.width, cfg.height), &std::free);
            if (!frame)
            {
                ok = false;
                break;
            }
            const std::filesystem::path file = cfg.out_dir / (std::string(name) + ".png");
            const std::size_t bytes = static_cast<std::size_t>(cfg.width) *
                                      static_cast<std::size_t>(cfg.height) * 3U;
            if (!platform::SaveRgb24PNG(file.string().c_str(),
                                        std::span<const std::uint8_t>(frame.get(), bytes),
                                        cfg.width, 0, 0, cfg.width, cfg.height))
            {
                ok = false;
                break;
            }
            const auto elapsed_ms =
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
                    .count();
            out.BeginObject()
                .Key("scene")
                .Value(name)
                .Key("path")
                .Value(file.string())
                .Key("ms")
                .Value(elapsed_ms)
                .EndObject();
        }
        out.EndArray();
    }
    platform::ShutdownPlatform();
    return ok;
}
} // namespace

int main(int argc, char** argv)
{
    std::span<char*> args(argv + 1, static_cast<std::size_t>(argc - 1));
    Writer out;
    out.BeginObject();
    if (args.empty())
    {
        Catalog(out);
    }
    const bool effect = !args.empty() && std::string_view(args.front()) == "--effect";
    const bool showcase =
        !args.empty() && std::string_view(args.front()) == "--synthetic-showcase";
    const bool ok = showcase ? SyntheticShowcase(out, args.subspan(1))
                    : effect ? Effect(out, args.subspan(1))
                             : Settings(out, args);
    if (!ok)
    {
        return EXIT_FAILURE;
    }
    const auto result = out.EndObject().Take();
    std::puts(result.c_str());
    return EXIT_SUCCESS;
}
