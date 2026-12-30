#pragma once

#include "engine/core/i18n/bitmap_font.h"
#include "engine/core/i18n/catalog.h"
#include "engine/core/i18n/format.h"
#include "engine/core/i18n/locale_id.h"

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace core::i18n
{

struct OutlineFontData
{
    std::vector<std::uint8_t> regular;
    std::vector<std::uint8_t> bold;

    [[nodiscard]] bool Empty() const noexcept { return regular.empty() && bold.empty(); }

    [[nodiscard]] bool operator==(const OutlineFontData& other) const noexcept = default;
};

struct LocaleLayer
{
    LocaleId locale;
    StringTable strings;
};

struct LocalizationSnapshot
{
    StringTable script_strings;
    StringTable mod_strings;
    StringTable local_strings;
    std::vector<LocaleLayer> locale_chain;
    StringTable fallback_strings;

    BitmapFont mod_font;
    BitmapFont local_font;
    BitmapFont language_font;
    OutlineFontData mod_outline_fonts;
    OutlineFontData local_outline_fonts;
    OutlineFontData language_outline_fonts;

    LocaleId active_locale;
    std::string active_locale_tag;
    std::uint64_t content_revision = 0U;
    std::uint64_t font_revision = 0U;

    [[nodiscard]] std::uint64_t CombinedRevision() const noexcept
    {
        return content_revision + font_revision;
    }

    // Precedence: script > mod > local > locale-chain > fallback > call-site fallback.
    [[nodiscard]] std::string_view Text(std::string_view id, std::string_view fallback) const;
    [[nodiscard]] std::string_view TextWithLocal(std::string_view id, const StringTable& local,
                                                 std::string_view fallback) const;
    [[nodiscard]] bool ContainsPrefix(std::string_view prefix) const noexcept;
    [[nodiscard]] bool HasTranslations() const noexcept;
};

struct LocalCatalogState
{
    StringTable strings;
    BitmapFont font;
    OutlineFontData outline_fonts;
    std::filesystem::path watch_directory;
    std::uint64_t dir_fingerprint = 0U;

    [[nodiscard]] bool LoadCatalog(std::string_view data);
    void LoadFromDirectory(const std::filesystem::path& directory, bool& content_changed,
                           bool& font_changed);
    [[nodiscard]] bool PollDirectoryReload(bool& content_changed, bool& font_changed);
};

class LocalizationService
{
public:
    LocalizationService();

    [[nodiscard]] std::shared_ptr<const LocalizationSnapshot> Snapshot() const;

    void SetScriptCatalog(CatalogEntries entries);
    [[nodiscard]] bool ApplyModCatalog(std::string_view data, std::string_view font = {},
                                       std::span<const std::string> extra_tables = {},
                                       OutlineFontData outline_fonts = {});
    void SetModOutlineFonts(OutlineFontData outline_fonts);
    [[nodiscard]] bool ApplyLanguage(std::string_view data, std::string_view font,
                                     const std::filesystem::path& directory = {},
                                     std::span<const std::string> extra_tables = {},
                                     OutlineFontData outline_fonts = {});
    [[nodiscard]] bool PollLanguageTablesReload();

    // Standalone local catalog and BCP-47 locale-chain management.
    [[nodiscard]] bool SetLocalCatalog(std::string_view data);
    void LoadLocalFromDirectory(const std::filesystem::path& directory);
    [[nodiscard]] bool PollLocalReload();

    [[nodiscard]] bool RegisterLocaleCatalog(const LocaleId& locale, std::string_view data);
    [[nodiscard]] bool SetActiveLocale(const LocaleId& locale);
    [[nodiscard]] bool SetFallbackCatalog(std::string_view data);

    void BumpContentRevision();
    void BumpFontRevision();

    [[nodiscard]] std::string_view Text(std::string_view id, std::string_view fallback) const;
    [[nodiscard]] std::string_view TextWithLocal(std::string_view id, const StringTable& local,
                                                 std::string_view fallback) const;
    [[nodiscard]] FormatResult Format(std::string_view id, std::span<const FormatArg> args,
                                      std::string_view fallback) const;
    [[nodiscard]] FormatResult FormatWithLocal(std::string_view id, const StringTable& local,
                                               std::span<const FormatArg> args,
                                               std::string_view fallback) const;
    [[nodiscard]] bool ContainsPrefix(std::string_view prefix) const;
    [[nodiscard]] bool HasTranslations() const noexcept;

    [[nodiscard]] const BitmapFont& ModFont() const noexcept;
    [[nodiscard]] const BitmapFont& LocalFont() const noexcept;
    [[nodiscard]] const BitmapFont& LanguageFont() const noexcept;
    [[nodiscard]] const OutlineFontData& ModOutlineFonts() const noexcept;
    [[nodiscard]] const OutlineFontData& LocalOutlineFonts() const noexcept;
    [[nodiscard]] const OutlineFontData& LanguageOutlineFonts() const noexcept;

    [[nodiscard]] std::uint64_t ContentRevision() const noexcept;
    [[nodiscard]] std::uint64_t FontRevision() const noexcept;
    [[nodiscard]] std::uint64_t CombinedRevision() const noexcept;
    [[nodiscard]] std::string_view ActiveLocaleTag() const noexcept;

    [[nodiscard]] static bool ValidateModCatalog(std::string_view data, std::string_view font = {},
                                                 std::span<const std::string> extra_tables = {});

private:
    void RebuildLocaleChainLocked(LocalizationSnapshot& next) const;

    mutable std::mutex m_mutex;
    std::shared_ptr<const LocalizationSnapshot> m_snapshot;
    std::string m_language_base_data;
    std::vector<std::string> m_language_base_tables;
    std::filesystem::path m_language_tables_dir;
    std::uint64_t m_language_tables_fingerprint = 0U;
    std::map<std::string, StringTable, std::less<>> m_locale_registry;
    LocalCatalogState m_local_state;
};

} // namespace core::i18n
