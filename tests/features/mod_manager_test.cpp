#include "../suite.h"
#include "engine/assets/asset_source.h"
#include "engine/layout/hud_layout.h"
#include "engine/modding/mod_manager.h"
#include "engine/settings/options.h"
#include "engine/ui/toolkit/localization.h"
#include "engine/ui/toolkit/theme.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace
{
struct Harness
{
    runtime::Options options;
    runtime::Settings settings;
    runtime::LaunchOverrides overrides{settings, settings};
    modding::ModManager manager;

    bool Open(const char* root = ".", const char* config = "config")
    {
        return manager.Open(options, root, config, settings, overrides);
    }

    bool Toggle(std::size_t index) { return manager.Toggle(index, settings, overrides); }
};

bool Select()
{
    Harness h;
    constexpr auto kCount = 3U;
    constexpr auto kProfile = 0U;
    constexpr auto kSky = 1U;
    constexpr auto kSun = 2U;
    if (!h.Open() || h.manager.Items().size() != kCount || !h.manager.Manifest().empty() ||
        h.Toggle(kCount) || !h.Toggle(kProfile) || h.manager.HasScripts())
    {
        return false;
    }
    auto& sky = h.manager.Items()[kSky];
    sky.pack.scripts.emplace("control.luau", "return");
    if (!h.Toggle(kSky) || !h.manager.TakeStartPending())
    {
        return false;
    }
    sky.started = true;
    return h.Toggle(kSun) && !sky.enabled && !sky.started && !h.manager.HasScripts() &&
           h.manager.TakeStartPending() && h.manager.Items()[kSun].enabled &&
           ui::ActiveModTheme() && ui::ActiveModTheme()->emblem.front() == '1' &&
           h.manager.Manifest().contains("fast-profile profile ") &&
           h.manager.Manifest().contains("sun2 theme ");
}

bool Isolated()
{
    Harness h;
    h.options.headless = true;
    Harness v;
    v.options.vanilla = true;
    Harness conflicting;
    conflicting.options.mod_ids = {"sky", "sun2"};
    Harness missing;
    missing.options.mod_ids = {"unknown"};
    return h.Open() && h.manager.Manifest().empty() && v.Open() && v.manager.Items().empty() &&
           !missing.Open() && !conflicting.Open();
}

bool BundledAndInstalled()
{
    Harness h;
    if (!h.Open("bundle", "bundle-settings"))
    {
        return false;
    }
    const auto& items = h.manager.Items();
    return items.size() == 3U && items[0].pack.id == "bundled" && items[1].pack.id == "installed" &&
           items[2].pack.id == "shared" && items[2].pack.name == "Installed version" &&
           h.manager.Manifest().empty() && !h.manager.HasScripts() && h.Toggle(0) &&
           !h.manager.HasScripts() && items[0].enabled;
}

bool ExternalMedia()
{
    Harness h;
    h.options.headless = true;
    h.options.mods_dir = "external";
    h.options.mod_ids = {"chosen", "opening", "score"};
    if (!h.Open(".", "media-settings"))
    {
        return false;
    }
    runtime::AssetSource vfs;
    using Bytes = std::vector<std::uint8_t>;
    return vfs.MountEnabledPacks(h.manager.SessionMediaPaths()) == 3U &&
           vfs.ReadAll("media/xa/pcm16-v1") == Bytes{'1'} &&
           vfs.ReadAll("media/movies/opening.mpg") == Bytes{'A'} &&
           vfs.FindEmiOverride("BIN/ETC/DEMO.EMI", 1) == Bytes{'B'} &&
           !vfs.Exists("media/disabled");
}

bool Changed()
{
    Harness h;
    constexpr auto kSun = 2U;
    return h.Open("updated") && !h.manager.Items()[0].enabled && !h.manager.Items()[1].enabled &&
           h.manager.Items()[kSun].enabled && h.Toggle(kSun) && !h.manager.HasScripts() &&
           h.manager.Manifest().empty();
}

bool MergedLanguages()
{
    ui::Localization text;
    const auto open = [&](Harness& h, std::string_view label)
    {
        h.manager.SetLocalization(text.Layers());
        return h.Open("language-root", "language-config") &&
               text.Text("tab.game.label", "Game") == label;
    };
    {
        Harness h;
        h.options.lang = "fr-CA";
        if (!open(h, "Jeu"))
        {
            return false;
        }
        const auto names = h.manager.Languages();
        const auto german = std::ranges::find(names, "German (updated)");
        if (names.size() != 4U || names[0] != "Auto" || names[1] != "English" ||
            german == names.end() || std::ranges::find(names, "French") == names.end() ||
            !h.manager.SelectLanguage(static_cast<int>(german - names.begin())))
        {
            return false;
        }
    }
    {
        Harness replay;
        replay.options.headless = true;
        replay.options.lang = "fr-CA";
        if (!open(replay, "Jeu"))
        {
            return false;
        }
    }
    Harness restart;
    return open(restart, "Spiel");
}

bool Localized()
{
    constexpr std::string_view kKey = "tab.game.label";
    ui::Localization text;
    {
        Harness h;
        h.manager.SetLocalization(text.Layers());
        h.options.mods_dir = "locales/mods";
        if (!h.Open() || h.manager.Items().size() != 2U || text.HasTranslations() || !h.Toggle(0) ||
            text.Text(kKey, "Game") != "Juego" || !h.Toggle(1) ||
            text.Text(kKey, "Game") != "Jogo" || h.manager.Items()[0].enabled ||
            !h.manager.Manifest().starts_with("pt localization ") || h.manager.HasScripts() ||
            !h.Toggle(1) || text.HasTranslations() || !h.Toggle(0))
        {
            return false;
        }
    }
    return !text.HasTranslations() && text.Text(kKey, "Game") == "Game";
}

bool Scripted()
{
    constexpr std::size_t kBeta = 0;
    constexpr std::size_t kFoe = 1;
    constexpr std::size_t kInternals = 2;
    constexpr std::size_t kZeta = 3;
    const std::vector<std::size_t> ordered{kInternals, kZeta, kBeta};
    std::string token_before;
    std::string token_after;
    {
        Harness h;
        if (!h.Open("scripted", "scripted-config") || h.manager.Items().size() != 4U ||
            !h.manager.LoadOrder().empty() || !h.manager.ActiveModSetToken().empty() ||
            h.Toggle(kBeta) || !h.Toggle(kZeta) || !h.Toggle(kBeta) || h.Toggle(kZeta) ||
            h.Toggle(kFoe) || !h.manager.NeedsConsent(kInternals) || h.Toggle(kInternals) ||
            !h.manager.Consent(kInternals) || !h.Toggle(kInternals) ||
            h.manager.LoadOrder() != ordered || h.manager.SettingValue(kInternals, 0) != 0)
        {
            return false;
        }
        token_before = h.manager.ActiveModSetToken();
        if (h.manager.SetSetting(kInternals, 0, 2) || !h.manager.SetSetting(kInternals, 0, 1))
        {
            return false;
        }
        token_after = h.manager.ActiveModSetToken();
        if (token_before.empty() || token_after.empty() || token_before == token_after ||
            !token_after.starts_with("internalsmod@1.0,zeta@0,beta@0#"))
        {
            return false;
        }
    }
    Harness again;
    Harness named;
    named.options.headless = true;
    named.options.mod_ids = {"beta", "zeta"};
    Harness unaccepted;
    unaccepted.options.headless = true;
    unaccepted.options.mod_ids = {"internalsmod"};
    Harness vanilla;
    vanilla.options.vanilla = true;
    return again.Open("scripted", "scripted-config") && again.manager.LoadOrder() == ordered &&
           again.manager.SettingValue(kInternals, 0) == 1 &&
           again.manager.ActiveModSetToken() == token_after &&
           named.Open("scripted", "named-config") &&
           named.manager.LoadOrder() == std::vector<std::size_t>{kZeta, kBeta} &&
           !unaccepted.Open("scripted", "unaccepted-config") &&
           vanilla.Open("scripted", "scripted-config") && vanilla.manager.LoadOrder().empty() &&
           vanilla.manager.ActiveModSetToken().empty();
}

bool ConflictingLocales()
{
    Harness h;
    h.options.mods_dir = "locales/mods";
    h.options.mod_ids = {"es", "pt"};
    return !h.Open();
}

bool Textured()
{
    Harness h;
    if (!h.Open("textures") || h.manager.Items().size() != 2U)
    {
        return false;
    }
    const auto& pack = h.manager.Items()[0].pack;
    const unsigned before = h.settings.internal_res;
    if (!pack.textures || pack.texture_digest.size() != 64U ||
        pack.profile.find("internal_res") == std::string::npos ||
        !h.manager.TexturePackPaths().empty() || !h.Toggle(0) ||
        h.manager.TexturePackPaths().size() != 1U || h.settings.internal_res != 2 ||
        !h.manager.Manifest().starts_with("ui-fonts textures "))
    {
        return false;
    }
    return h.Toggle(1) && h.manager.TexturePackPaths().size() == 2U &&
           h.manager.SessionMediaPaths().empty() && h.Toggle(0) &&
           h.manager.TexturePackPaths().size() == 1U && h.Toggle(1) &&
           h.manager.TexturePackPaths().empty() && h.settings.internal_res == before &&
           h.manager.Manifest().empty();
}

bool CheckDefaultHudState(const char* config_name, bool expect_enabled)
{
    Harness h;
    if (!h.Open("defaults", config_name) || h.manager.Items().size() != 2U)
    {
        return false;
    }
    const auto& items = h.manager.Items();
    const std::size_t hud = items[0].pack.id == "widescreen-hud" ? 0U : 1U;
    const std::size_t script = 1U - hud;
    return items[hud].enabled == expect_enabled && !items[script].enabled &&
           bool(runtime::ActiveWidescreenHUDLayout()) == expect_enabled;
}

bool DefaultEnabledAndOptOut()
{
    {
        Harness first;
        if (!first.Open("defaults", "defaults-config") || first.manager.Items().size() != 2U)
        {
            return false;
        }
        const auto& items = first.manager.Items();
        const std::size_t hud = items[0].pack.id == "widescreen-hud" ? 0U : 1U;
        const std::size_t script = 1U - hud;
        if (!items[hud].enabled || items[script].enabled || !runtime::ActiveWidescreenHUDLayout() ||
            !first.Toggle(hud) || items[hud].enabled || runtime::ActiveWidescreenHUDLayout())
        {
            return false;
        }
    }
    {
        Harness opted_out;
        if (!opted_out.Open("defaults", "defaults-config") ||
            opted_out.manager.Items().size() != 2U)
        {
            return false;
        }
        const auto& items = opted_out.manager.Items();
        const std::size_t hud = items[0].pack.id == "widescreen-hud" ? 0U : 1U;
        if (items[hud].enabled || runtime::ActiveWidescreenHUDLayout() || !opted_out.Toggle(hud) ||
            !items[hud].enabled || !runtime::ActiveWidescreenHUDLayout())
        {
            return false;
        }
    }
    if (!CheckDefaultHudState("defaults-config", true))
    {
        return false;
    }
    Harness vanilla;
    vanilla.options.vanilla = true;
    return vanilla.Open("defaults", "defaults-config") && vanilla.manager.Items().empty() &&
           !runtime::ActiveWidescreenHUDLayout();
}
}

namespace
{
int RunTest(int /*argc*/, char** /*argv*/)
{
    if (!Select() || ui::ActiveModTheme() || !Isolated() || !BundledAndInstalled() || !Changed() ||
        !MergedLanguages() || !Localized() || !ConflictingLocales() || !Scripted() || !Textured() ||
        !ExternalMedia() || !DefaultEnabledAndOptOut() || runtime::ActiveWidescreenHUDLayout())
    {
        std::fputs("Selection, exclusivity or invalidation failed\n", stderr);
        return 1;
    }
    Harness empty;
    return empty.Open() && empty.manager.Manifest().empty() ? 0 : 1;
}

const test_suite::Entry kEntry{"mod_manager_test", RunTest};

} // namespace
