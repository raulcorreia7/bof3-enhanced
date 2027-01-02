#include "engine/core/fs/fs.h"
#include "engine/core/i18n/locale_id.h"
#include "engine/core/log/log.h"
#include "engine/core/text/strings.h"
#include "engine/modding/mod_catalog.h"
#include "engine/modding/mod_manager.h"
#include "engine/platform/api/host_os.h"
#include "sdk/runtime/mod_ui.h"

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

namespace modding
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

int MatchLocale(const std::vector<ModPack>& packs, const platform::LocaleInfo& locale)
{
    if (locale.language.empty())
    {
        return kAutomatic;
    }
    std::string prefix = "locale-" + core::string::LowerAscii(locale.language);
    if (prefix == "locale-en")
    {
        return kEnglish;
    }
    prefix += '-';
    std::string region = core::string::LowerAscii(locale.country);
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
    const auto locales = platform::HostOs().PreferredLocales();
    for (const auto& locale : locales)
    {
        const int match = MatchLocale(packs, locale);
        if (match != kAutomatic)
        {
            return match;
        }
    }
    return kEnglish;
}

void MergeLanguageDir(const std::filesystem::path& dir, std::vector<ModPack>& languages)
{
    for (auto& pack : DiscoverMods(dir))
    {
        if (!pack.id.starts_with("locale-") || pack.id == "locale-en" ||
            !runtime::ValidateModCatalogUi(pack.localization, pack.font_hex,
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
    const auto stream = core::fs::OpenFile(file, "rb");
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

void ModManager::OpenLanguages(LanguageRoots roots, std::string_view requested)
{
    const auto bundled_dir = roots.bundled / "languages";
    MergeLanguageDir(bundled_dir, m_languages);
    if (!roots.user.empty())
    {
        const auto user_dir = roots.user / "languages";
        if (user_dir != bundled_dir)
        {
            MergeLanguageDir(user_dir, m_languages);
        }
    }
    if (m_languages.empty())
    {
        return;
    }
    m_system_language = SystemLanguage(m_languages);
    if (!roots.user.empty())
    {
        m_language_file = roots.user / "language.txt";
    }
    if (const auto tag = core::i18n::LocaleId::Parse(requested))
    {
        const int match = MatchLocale(m_languages, {tag->language, tag->region});
        ApplyLanguage(match == kAutomatic ? kEnglish : match);
        return;
    }
    ApplyLanguage(m_language_file.empty() ? kAutomatic
                                          : LoadSavedLanguageIndex(m_language_file, m_languages));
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
            runtime::OutlineFontSet{.regular = pack.ui.fonts.regular, .bold = pack.ui.fonts.bold}))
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
        if (!core::fs::EnsureParentDir(m_language_file) ||
            !core::fs::WriteFileAtomic(m_language_file, {bytes, id.size()}))
        {
            core::Log::Warn("language",
                            "Could not save menu language. Selection applies to this run only.");
        }
    }
    return true;
}
} // namespace modding
