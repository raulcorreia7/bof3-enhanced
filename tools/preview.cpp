// Optional desktop probe for tools/preview.py. The app supplies the settings and the particle pass.
#include "compat/psx/psyq/libgpu.h"

#include "engine/core/json/json.h"
#include "engine/feedback/mechanic_catalog.h"
#include "engine/feedback/visual_feedback.h"
#include "engine/settings/options.h"
#include "engine/settings/setting_text.h"
#include "engine/settings/settings_meta.h"
#include "engine/settings/settings_table.h"
#include "engine/platform/video/video.h"
#include "engine/platform/video/visual_fx_system.h"
#include "engine/platform/video/widescreen.h"
#include "engine/platform/window/host.h"
#include "sdk/runtime/feedback.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdio>
#include <cstdlib>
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

struct Aura
{
    std::string_view label;
    std::uint16_t status = 0;
    std::uint16_t flags = 0;
    std::uint8_t hint = 0;
};

constexpr std::array kAuras{
    Aura{"Paralysis", 1U << 2U},
    Aura{"Blind", 1U << 3U},
    Aura{"Silence", 1U << 4U},
    Aura{"Confusion", 1U << 5U},
    Aura{"Sleep", 1U << 6U},
    Aura{"Poison", 1U << 7U},
    Aura{"Petrified", 1U << 8U},
    Aura{"Egg", 1U << 11U},
    Aura{"Barrier", 0, SceneAuraWardBarrier},
    Aura{"Focus", 0, SceneAuraStanceFocus},
    Aura{"Examine", 0, SceneAuraStanceFocus, 10},
    Aura{"Learn", 0, SceneAuraStanceFocus, 11},
    Aura{"Offense up", 0, SceneAuraStatBuff},
    Aura{"Defense up", 0, SceneAuraStatBuff, 1},
    Aura{"Speed up", 0, SceneAuraStatBuff, 2},
    Aura{"Mind up", 0, SceneAuraStatBuff, 3},
    Aura{"Stat down", 0, SceneAuraStatDebuff},
    Aura{"Holy vulnerability", 0, SceneAuraVulnCurse},
    Aura{"Fire vulnerability", 0, SceneAuraVulnFire},
};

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
    for (const auto& aura : kAuras)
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
    if ((kind == "aura" && slot < kAuras.size()) ||
        (kind == "crest" && slot < runtime::kMechanicDragonFormCount))
    {
        const Aura aura = kind == "aura"
                              ? kAuras[slot]
                              : Aura{"", 0, SceneAuraDragonForm, static_cast<std::uint8_t>(slot)};
        field.region = SceneBattle;
        field.combatant_count = 1U;
        field.combatants[0] = {.screen_x = 160,
                               .screen_y = 130,
                               .status_flags = aura.status,
                               .aura_flags =
                                   static_cast<std::uint16_t>(SceneAuraActive | aura.flags),
                               .form_or_stat_hint = aura.hint,
                               .surface = {},
                               .view_z = 0.0F};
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
    if (!(effect ? Effect(out, args.subspan(1)) : Settings(out, args)))
    {
        return EXIT_FAILURE;
    }
    const auto result = out.EndObject().Take();
    std::puts(result.c_str());
    return EXIT_SUCCESS;
}
