#include "base/fs.h"
#include "base/log.h"
#include "base/strings.h"
#include "engine/localization.h"
#include "features/mods/mod_catalog.h"
#include "features/mods/mod_manager.h"
#include <SDL3/SDL_locale.h>
#include <SDL3/SDL_stdinc.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace runtime
{
namespace
{
constexpr int kAutomatic = 0;
constexpr int kEnglish = 1;
constexpr int kFirstLanguage = 2;

int FindPack(const std::vector<ModPack>& packs, std::string_view id)
{
    const auto it = std::ranges::find(packs, id, &ModPack::id);
    return it == packs.end() ? kAutomatic : kFirstLanguage + static_cast<int>(it - packs.begin());
}

int MatchLocale(const std::vector<ModPack>& packs, const SDL_Locale& locale)
{
    if (locale.language == nullptr)
    {
        return kAutomatic;
    }
    std::string prefix = "locale-" + core::LowerAscii(locale.language);
    if (prefix == "locale-en")
    {
        return kEnglish;
    }
    prefix += '-';
    std::string region = locale.country ? core::LowerAscii(locale.country) : std::string{};
    if (prefix == "locale-zh-" && (region == "hk" || region == "mo"))
    {
        region = "tw";
    }
    const int exact = FindPack(packs, prefix + region);
    if (exact != kAutomatic)
    {
        return exact;
    }
    const auto first = std::ranges::find_if(packs, [&](const ModPack& pack)
                                            { return pack.id.starts_with(prefix); });
    return first == packs.end() ? kAutomatic
                                : kFirstLanguage + static_cast<int>(first - packs.begin());
}

int SystemLanguage(const std::vector<ModPack>& packs)
{
    int count = 0;
    const std::unique_ptr<SDL_Locale*, decltype(&SDL_free)> locales(SDL_GetPreferredLocales(&count),
                                                                    &SDL_free);
    for (int i = 0; locales && i < count; ++i)
    {
        const int match = MatchLocale(packs, *locales.get()[i]);
        if (match != kAutomatic)
        {
            return match;
        }
    }
    return kEnglish;
}
}

namespace
{
void MergeLanguageDir(const std::filesystem::path& dir, std::vector<ModPack>& languages)
{
    for (auto& pack : DiscoverMods(dir))
    {
        if (!pack.id.starts_with("locale-") || pack.id == "locale-en" ||
            !ui::Localization::ValidateModCatalog(pack.localization, pack.font_hex,
                                                  pack.localization_tables))
        {
            continue;
        }
        const int existing = FindPack(languages, pack.id);
        if (existing >= kFirstLanguage)
        {
            languages[static_cast<std::size_t>(existing - kFirstLanguage)] = std::move(pack);
        }
        else
        {
            languages.push_back(std::move(pack));
        }
    }
}

int LoadSavedLanguageIndex(const std::filesystem::path& file, const std::vector<ModPack>& languages)
{
    const auto stream = core::OpenFile(file, "rb");
    if (!stream)
    {
        return kAutomatic;
    }
    constexpr std::size_t kMaxIDBytes = 128;
    std::array<char, kMaxIDBytes> buffer{};
    const auto length = std::fread(buffer.data(), 1U, buffer.size(), stream.get());
    const std::string_view id(buffer.data(), length);
    return id == "locale-en" ? kEnglish : FindPack(languages, id);
}
} // namespace

void ModManager::OpenLanguages(const std::filesystem::path& directory,
                               const std::filesystem::path& config)
{
    MergeLanguageDir(directory, m_languages);
    if (!config.empty())
    {
        const std::filesystem::path user_dir = config / "languages";
        if (user_dir != directory)
        {
            MergeLanguageDir(user_dir, m_languages);
        }
    }
    if (m_languages.empty())
    {
        return;
    }
    m_system_language = SystemLanguage(m_languages);
    int index = kAutomatic;
    if (!config.empty())
    {
        m_language_file = config / "language.txt";
        index = LoadSavedLanguageIndex(m_language_file, m_languages);
    }
    ApplyLanguage(index);
}

std::vector<std::string> ModManager::Languages() const
{
    if (m_languages.empty())
    {
        return {};
    }
    std::vector<std::string> names{"Auto", "English"};
    for (const auto& pack : m_languages)
    {
        names.push_back(pack.name);
    }
    return names;
}

bool ModManager::ApplyLanguage(int index)
{
    const int selected = index == kAutomatic ? m_system_language : index;
    const ModPack empty;
    const auto& pack = selected == kEnglish
                           ? empty
                           : m_languages[static_cast<std::size_t>(selected - kFirstLanguage)];
    const auto tables = m_language_file.empty()
                            ? std::filesystem::path{}
                            : m_language_file.parent_path() / "locales" /
                                  (selected == kEnglish ? "locale-en" : pack.id);
    if (m_localization != nullptr &&
        !m_localization->ApplyLanguage(
            pack.localization, pack.font_hex, tables, pack.localization_tables,
            ui::OutlineFontSet{.regular = pack.font_ui_ttf, .bold = pack.font_ui_bold_ttf}))
    {
        return false;
    }
    m_language_index = index;
    return true;
}

bool ModManager::SelectLanguage(int index)
{
    if (index < 0 || index >= kFirstLanguage + static_cast<int>(m_languages.size()) ||
        !ApplyLanguage(index))
    {
        return false;
    }
    if (!m_language_file.empty())
    {
        std::string_view id = index == kAutomatic ? "auto" : "locale-en";
        if (index >= kFirstLanguage)
        {
            id = m_languages[static_cast<std::size_t>(index - kFirstLanguage)].id;
        }
        const auto* bytes = reinterpret_cast<const std::uint8_t*>(id.data());
        if (!core::EnsureParentDir(m_language_file) ||
            !core::WriteFileAtomic(m_language_file, {bytes, id.size()}))
        {
            core::Log::Warn("language",
                            "Could not save menu language. Selection applies to this run only.");
        }
    }
    return true;
}
}
