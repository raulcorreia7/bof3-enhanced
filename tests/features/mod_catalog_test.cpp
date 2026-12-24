#include "../suite.h"
#include "features/mods/mod_catalog.h"

#include <cstddef>
#include <cstdio>
#include <string>
#include <vector>

namespace
{
bool IsolatedPacks()
{
    const auto mods = runtime::DiscoverMods("valid");
    constexpr std::size_t kExpected = 4;
    if (mods.size() != kExpected)
    {
        return false;
    }
    const auto& first = mods.front();
    const auto& last = mods.back();
    return first.id == "zulu" && first.name == "First theme" && !first.mod &&
           first.theme == "color = 1" && first.profile.empty() && mods[1].theme == "color = 1" &&
           mods[2].profile == "schema_version = 1\n[display.resolution]\ninternal_res = 2" &&
           last.id == "alpha-test" && last.theme == "color = 2";
}

bool BundledPacks()
{
    const auto mods = runtime::DiscoverMods("bundle");
    constexpr std::size_t kExpected = 4;
    if (mods.size() != kExpected)
    {
        return false;
    }
    // Bundles expand in filename order: languages.pk4, then themes.pk4.
    std::string emblem(256, '0');
    for (std::size_t i = 0; i < emblem.size(); i += 4)
    {
        emblem.replace(i, 4, "0123");
    }
    return mods[0].id == "locale-en" && mods[0].localization == "tab.game.label = \"Game\"" &&
           mods[0].font_hex.empty() && mods[1].id == "locale-ja-jp" &&
           mods[1].font_hex == "glyphs" && mods[2].id == "lagoon" && mods[2].name == "Lagoon" &&
           mods[2].theme == "backdrop = 1\nemblem = \"" + emblem + "\"\n" &&
           mods[3].id == "orchid" && mods[3].theme == "backdrop = 2";
}

bool TexturePacks()
{
    const auto render = runtime::DiscoverMods("render");
    const auto dark = runtime::DiscoverMods("dark");
    const auto lit = runtime::DiscoverMods("lit");
    const auto raw = runtime::DiscoverMods("raw");
    return render.size() == 1 && dark.size() == 1 && lit.size() == 1 && raw.size() == 1 &&
           dark.front().textures && !dark.front().texture_digest.empty() &&
           render.front().texture_digest != dark.front().texture_digest &&
           dark.front().texture_digest != lit.front().texture_digest;
}

bool ExtraTexturePacks()
{
    const auto icons = runtime::DiscoverMods("icons");
    const auto recolored = runtime::DiscoverMods("recolored");
    const auto covered = runtime::DiscoverMods("covered");
    const auto lit = runtime::DiscoverMods("lit");
    return icons.size() == 1 && recolored.size() == 1 && icons.front().textures &&
           icons.front().texture_digest != recolored.front().texture_digest &&
           runtime::DiscoverMods("raw-covered").size() == 1 && covered.size() == 1 &&
           lit.size() == 1 && covered.front().texture_digest != lit.front().texture_digest;
}

bool ScriptEntryPacks()
{
    const auto mods = runtime::DiscoverMods("script-entries");
    if (mods.size() != 2)
    {
        return false;
    }
    return mods[0].id == "alias-mod" && mods[0].scripts.contains("mod.luau") &&
           mods[1].id == "updates-mod" && mods[1].scripts.contains("data-updates.luau");
}

bool Limited()
{
    const auto mods = runtime::DiscoverMods("limit");
    return mods.size() == runtime::kMaxCatalogPacks && mods.front().id == "aa" &&
           mods.back().id == "jv";
}
}

namespace
{
int RunTest(int argc, char** argv)
{
    if (!IsolatedPacks() || !BundledPacks() || !TexturePacks() || !ExtraTexturePacks() ||
        !ScriptEntryPacks() || !Limited())
    {
        std::fputs("Pack order, isolation, content or limit failed\n", stderr);
        return 1;
    }
    for (int i = 1; i < argc; ++i)
    {
        const auto* path = argv[i];
        if (!runtime::DiscoverMods(path).empty())
        {
            std::fprintf(stderr, "Unexpected pack in %s\n", path);
            return 1;
        }
    }
    return 0;
}

const test_suite::Entry kEntry{"mod_catalog_test", RunTest};

} // namespace
