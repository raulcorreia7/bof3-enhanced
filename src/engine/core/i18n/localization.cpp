#include "engine/core/i18n/localization.h"

#include "engine/core/i18n/bitmap_font.h"
#include "engine/core/i18n/catalog.h"
#include "engine/core/i18n/format.h"
#include "engine/core/i18n/locale_id.h"
#include "engine/core/log/log.h"
#include "engine/core/math/hash.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace core::i18n
{
namespace
{

void HashBytes(std::uint64_t& hash, std::string_view bytes) noexcept
{
    hash = core::hash::Fnv1a64Update(hash, bytes);
}

void HashU64(std::uint64_t& hash, std::uint64_t value) noexcept
{
    hash = core::hash::Fnv1a64UpdateLe64(hash, value);
}

void HashFileStat(std::uint64_t& hash, const std::filesystem::path& path)
{
    HashBytes(hash, path.filename().generic_string());
    std::error_code ec;
    const auto status = std::filesystem::status(path, ec);
    if (ec || status.type() == std::filesystem::file_type::not_found ||
        !std::filesystem::is_regular_file(status))
    {
        HashU64(hash, 0U);
        return;
    }
    HashU64(hash, 1U);
    HashU64(hash, static_cast<std::uint64_t>(std::filesystem::file_size(path, ec)));
    const auto mtime = std::filesystem::last_write_time(path, ec);
    HashU64(hash, static_cast<std::uint64_t>(mtime.time_since_epoch().count()));
}

std::uint64_t ComputeLocalDirFingerprint(const std::filesystem::path& directory)
{
    std::uint64_t hash = core::hash::kFnv1a64OffsetBasis;
    HashFileStat(hash, directory / "localization.toml");
    HashFileStat(hash, directory / "localization.hex");
    HashFileStat(hash, directory / "localization/fonts/ui.ttf");
    HashFileStat(hash, directory / "localization/fonts/ui.otf");
    HashFileStat(hash, directory / "localization/fonts/ui_bold.ttf");
    HashFileStat(hash, directory / "localization/fonts/ui_bold.otf");
    HashU64(hash, ComputeTableDirFingerprint(directory / "localization"));
    return hash;
}

std::vector<std::uint8_t> LoadFirstOutlineFont(const std::filesystem::path& fonts_dir,
                                               std::string_view ttf_name, std::string_view otf_name)
{
    if (auto bytes = ReadBoundedBinaryFile(fonts_dir / ttf_name, kMaxOutlineFontBytes);
        !bytes.empty())
    {
        return bytes;
    }
    return ReadBoundedBinaryFile(fonts_dir / otf_name, kMaxOutlineFontBytes);
}

OutlineFontData LoadLocalOutlineFonts(const std::filesystem::path& directory)
{
    const auto fonts_dir = directory / "localization/fonts";
    return OutlineFontData{
        .regular = LoadFirstOutlineFont(fonts_dir, "ui.ttf", "ui.otf"),
        .bold = LoadFirstOutlineFont(fonts_dir, "ui_bold.ttf", "ui_bold.otf"),
    };
}

} // namespace

std::string_view LocalizationSnapshot::TextWithLocal(std::string_view id, const StringTable& local,
                                                     std::string_view fallback) const
{
    if (const auto hit = script_strings.TryFind(id); hit.has_value())
    {
        return *hit;
    }
    if (const auto hit = mod_strings.TryFind(id); hit.has_value())
    {
        return *hit;
    }
    if (const auto hit = local.TryFind(id); hit.has_value())
    {
        return *hit;
    }
    for (const LocaleLayer& layer : locale_chain)
    {
        if (const auto hit = layer.strings.TryFind(id); hit.has_value())
        {
            return *hit;
        }
    }
    if (const auto hit = fallback_strings.TryFind(id); hit.has_value())
    {
        return *hit;
    }
    return fallback;
}

std::string_view LocalizationSnapshot::Text(std::string_view id, std::string_view fallback) const
{
    return TextWithLocal(id, local_strings, fallback);
}

bool LocalizationSnapshot::ContainsPrefix(std::string_view prefix) const noexcept
{
    if (script_strings.ContainsPrefix(prefix) || mod_strings.ContainsPrefix(prefix) ||
        local_strings.ContainsPrefix(prefix) || fallback_strings.ContainsPrefix(prefix))
    {
        return true;
    }
    return std::ranges::any_of(locale_chain, [prefix](const LocaleLayer& layer) noexcept
                               { return layer.strings.ContainsPrefix(prefix); });
}

bool LocalizationSnapshot::HasTranslations() const noexcept
{
    if (!script_strings.Empty() || !mod_strings.Empty() || !local_strings.Empty() ||
        !fallback_strings.Empty())
    {
        return true;
    }
    return std::ranges::any_of(locale_chain, [](const LocaleLayer& layer) noexcept
                               { return !layer.strings.Empty(); });
}

bool LocalCatalogState::LoadCatalog(std::string_view data)
{
    StringTable parsed;
    if (!parsed.ParseToml(data))
    {
        return false;
    }
    strings = std::move(parsed);
    return true;
}

void LocalCatalogState::LoadFromDirectory(const std::filesystem::path& directory,
                                          bool& content_changed, bool& font_changed)
{
    watch_directory = directory;
    dir_fingerprint = ComputeLocalDirFingerprint(directory);

    StringTable candidate_strings;
    const auto catalog_path = directory / "localization.toml";
    if (const auto catalog = ReadBoundedTextFile(catalog_path, kMaxCatalogBytes);
        catalog && !candidate_strings.ParseToml(*catalog))
    {
        core::Log::Warn("localization", "Invalid catalog {}", catalog_path.string());
    }

    std::error_code ec;
    const auto table_files = SortedTomlFiles(directory / "localization", ec);
    std::size_t remaining = kMaxTotalTableBytes;
    for (const auto& path : table_files)
    {
        if (!candidate_strings.MergeTableFile(path, remaining, true))
        {
            core::Log::Warn("localization", "Invalid table {}", path.string());
        }
    }

    BitmapFont candidate_font;
    const auto font_path = directory / "localization.hex";
    if (const auto font_data = ReadBoundedTextFile(font_path, kMaxFontBytes);
        font_data && !candidate_font.LoadHex(*font_data))
    {
        core::Log::Warn("localization", "Invalid bitmap font {}", font_path.string());
    }

    OutlineFontData candidate_outlines = LoadLocalOutlineFonts(directory);

    content_changed = (candidate_strings != strings);
    font_changed = (candidate_font != font) || (candidate_outlines != outline_fonts);
    strings = std::move(candidate_strings);
    font = std::move(candidate_font);
    outline_fonts = std::move(candidate_outlines);
}

bool LocalCatalogState::PollDirectoryReload(bool& content_changed, bool& font_changed)
{
    content_changed = false;
    font_changed = false;
    if (watch_directory.empty())
    {
        return false;
    }
    const std::uint64_t next_fp = ComputeLocalDirFingerprint(watch_directory);
    if (next_fp == dir_fingerprint)
    {
        return false;
    }
    dir_fingerprint = next_fp;

    StringTable candidate_strings;
    const auto catalog_path = watch_directory / "localization.toml";
    if (const auto catalog = ReadBoundedTextFile(catalog_path, kMaxCatalogBytes);
        catalog && !candidate_strings.ParseToml(*catalog))
    {
        core::Log::Warn("localization", "Keeping active catalog; invalid reload of {}",
                        catalog_path.string());
        return false;
    }

    std::error_code ec;
    const auto table_files = SortedTomlFiles(watch_directory / "localization", ec);
    if (ec)
    {
        return false;
    }
    std::size_t remaining = kMaxTotalTableBytes;
    for (const auto& path : table_files)
    {
        if (!candidate_strings.MergeTableFile(path, remaining, true))
        {
            core::Log::Warn("localization", "Keeping active catalog; invalid reload of {}",
                            path.string());
            return false;
        }
    }

    BitmapFont candidate_font;
    const auto font_path = watch_directory / "localization.hex";
    if (const auto font_data = ReadBoundedTextFile(font_path, kMaxFontBytes);
        font_data && !candidate_font.LoadHex(*font_data))
    {
        core::Log::Warn("localization", "Keeping active bitmap font; invalid reload of {}",
                        font_path.string());
        return false;
    }

    OutlineFontData candidate_outlines = LoadLocalOutlineFonts(watch_directory);

    content_changed = (candidate_strings != strings);
    font_changed = (candidate_font != font) || (candidate_outlines != outline_fonts);
    strings = std::move(candidate_strings);
    font = std::move(candidate_font);
    outline_fonts = std::move(candidate_outlines);
    core::Log::Info("localization", "Reloaded local translations from {}",
                    watch_directory.string());
    return true;
}

LocalizationService::LocalizationService() : m_snapshot(std::make_shared<LocalizationSnapshot>()) {}

std::shared_ptr<const LocalizationSnapshot> LocalizationService::Snapshot() const
{
    const std::scoped_lock lock(m_mutex);
    return m_snapshot;
}

void LocalizationService::RebuildLocaleChainLocked(LocalizationSnapshot& next) const
{
    next.locale_chain.clear();
    if (next.active_locale.Empty())
    {
        return;
    }
    for (const LocaleId& ancestor : next.active_locale.ParentChain())
    {
        const auto found = m_locale_registry.find(ancestor.Canonical());
        if (found != m_locale_registry.end())
        {
            next.locale_chain.push_back(LocaleLayer{.locale = ancestor, .strings = found->second});
        }
    }
}

void LocalizationService::SetScriptCatalog(CatalogEntries entries)
{
    const std::scoped_lock lock(m_mutex);
    auto next = std::make_shared<LocalizationSnapshot>(*m_snapshot);
    next->script_strings.AssignEntries(std::move(entries));
    ++next->content_revision;
    m_snapshot = std::move(next);
}

bool LocalizationService::ApplyModCatalog(std::string_view data, std::string_view font,
                                          std::span<const std::string> extra_tables,
                                          OutlineFontData outline_fonts)
{
    StringTable candidate_strings;
    std::size_t remaining = kMaxTotalTableBytes;
    const bool has_catalog = !data.empty() || !extra_tables.empty();
    if (has_catalog &&
        ((!data.empty() && !candidate_strings.ParseToml(data)) ||
         !candidate_strings.MergeExtraTables(extra_tables, remaining) || candidate_strings.Empty()))
    {
        return false;
    }

    BitmapFont candidate_font;
    if ((!font.empty() && !has_catalog) || !candidate_font.LoadHex(font))
    {
        return false;
    }

    const std::scoped_lock lock(m_mutex);
    auto next = std::make_shared<LocalizationSnapshot>(*m_snapshot);
    const bool strings_changed = (candidate_strings != next->mod_strings);
    const bool fonts_changed =
        (candidate_font != next->mod_font) || (outline_fonts != next->mod_outline_fonts);
    next->mod_strings = std::move(candidate_strings);
    next->mod_font = std::move(candidate_font);
    next->mod_outline_fonts = std::move(outline_fonts);
    if (strings_changed || (!strings_changed && !fonts_changed))
    {
        ++next->content_revision;
    }
    if (fonts_changed)
    {
        ++next->font_revision;
    }
    m_snapshot = std::move(next);
    return true;
}

void LocalizationService::SetModOutlineFonts(OutlineFontData outline_fonts)
{
    const std::scoped_lock lock(m_mutex);
    auto next = std::make_shared<LocalizationSnapshot>(*m_snapshot);
    next->mod_outline_fonts = std::move(outline_fonts);
    ++next->font_revision;
    m_snapshot = std::move(next);
}

bool LocalizationService::ApplyLanguage(std::string_view data, std::string_view font,
                                        const std::filesystem::path& directory,
                                        std::span<const std::string> extra_tables,
                                        OutlineFontData outline_fonts)
{
    StringTable candidate_strings;
    std::size_t remaining = kMaxTotalTableBytes;
    if ((!data.empty() && !candidate_strings.ParseToml(data)) ||
        !candidate_strings.MergeExtraTables(extra_tables, remaining))
    {
        return false;
    }

    BitmapFont candidate_font;
    if (!candidate_font.LoadHex(font))
    {
        return false;
    }

    if (!candidate_strings.LoadDirectoryTables(directory))
    {
        core::Log::Warn("localization", "Invalid or duplicate text tables in {}",
                        directory.string());
        return false;
    }

    const std::scoped_lock lock(m_mutex);
    auto next = std::make_shared<LocalizationSnapshot>(*m_snapshot);
    const bool fonts_changed =
        (candidate_font != next->language_font) || (outline_fonts != next->language_outline_fonts);

    next->locale_chain.clear();
    if (!candidate_strings.Empty())
    {
        next->locale_chain.push_back(
            LocaleLayer{.locale = next->active_locale, .strings = std::move(candidate_strings)});
    }
    next->language_font = std::move(candidate_font);
    next->language_outline_fonts = std::move(outline_fonts);
    ++next->content_revision;
    if (fonts_changed)
    {
        ++next->font_revision;
    }

    m_language_base_data.assign(data);
    m_language_base_tables.assign(extra_tables.begin(), extra_tables.end());
    m_language_tables_dir = directory;
    m_language_tables_fingerprint = ComputeTableDirFingerprint(directory);
    m_snapshot = std::move(next);
    return true;
}

bool LocalizationService::PollLanguageTablesReload()
{
    std::filesystem::path tables_dir;
    std::string base_data;
    std::vector<std::string> base_tables;
    {
        const std::scoped_lock lock(m_mutex);
        if (m_language_tables_dir.empty())
        {
            return false;
        }
        const std::uint64_t next_fp = ComputeTableDirFingerprint(m_language_tables_dir);
        if (next_fp == m_language_tables_fingerprint)
        {
            return false;
        }
        m_language_tables_fingerprint = next_fp;
        tables_dir = m_language_tables_dir;
        base_data = m_language_base_data;
        base_tables = m_language_base_tables;
    }

    StringTable candidate_strings;
    std::size_t remaining = kMaxTotalTableBytes;
    if ((!base_data.empty() && !candidate_strings.ParseToml(base_data)) ||
        !candidate_strings.MergeExtraTables(base_tables, remaining) ||
        !candidate_strings.LoadDirectoryTables(tables_dir))
    {
        core::Log::Warn("localization", "Keeping active language tables; invalid reload in {}",
                        tables_dir.string());
        return false;
    }

    const std::scoped_lock lock(m_mutex);
    auto next = std::make_shared<LocalizationSnapshot>(*m_snapshot);
    next->locale_chain.clear();
    if (!candidate_strings.Empty())
    {
        next->locale_chain.push_back(
            LocaleLayer{.locale = next->active_locale, .strings = std::move(candidate_strings)});
    }
    ++next->content_revision;
    m_snapshot = std::move(next);
    core::Log::Info("localization", "Reloaded language tables from {}", tables_dir.string());
    return true;
}

bool LocalizationService::SetLocalCatalog(std::string_view data)
{
    StringTable parsed;
    if (!parsed.ParseToml(data))
    {
        return false;
    }
    const std::scoped_lock lock(m_mutex);
    auto next = std::make_shared<LocalizationSnapshot>(*m_snapshot);
    next->local_strings = std::move(parsed);
    m_local_state.strings = next->local_strings;
    ++next->content_revision;
    m_snapshot = std::move(next);
    return true;
}

void LocalizationService::LoadLocalFromDirectory(const std::filesystem::path& directory)
{
    const std::scoped_lock lock(m_mutex);
    bool content_changed = false;
    bool font_changed = false;
    m_local_state.LoadFromDirectory(directory, content_changed, font_changed);
    auto next = std::make_shared<LocalizationSnapshot>(*m_snapshot);
    next->local_strings = m_local_state.strings;
    next->local_font = m_local_state.font;
    next->local_outline_fonts = m_local_state.outline_fonts;
    if (content_changed || (!content_changed && !font_changed))
    {
        ++next->content_revision;
    }
    if (font_changed)
    {
        ++next->font_revision;
    }
    m_snapshot = std::move(next);
}

bool LocalizationService::PollLocalReload()
{
    const std::scoped_lock lock(m_mutex);
    bool content_changed = false;
    bool font_changed = false;
    if (!m_local_state.PollDirectoryReload(content_changed, font_changed))
    {
        return false;
    }
    auto next = std::make_shared<LocalizationSnapshot>(*m_snapshot);
    next->local_strings = m_local_state.strings;
    next->local_font = m_local_state.font;
    next->local_outline_fonts = m_local_state.outline_fonts;
    if (content_changed || (!content_changed && !font_changed))
    {
        ++next->content_revision;
    }
    if (font_changed)
    {
        ++next->font_revision;
    }
    m_snapshot = std::move(next);
    return true;
}

bool LocalizationService::RegisterLocaleCatalog(const LocaleId& locale, std::string_view data)
{
    if (locale.Empty())
    {
        return false;
    }
    StringTable parsed;
    if (!parsed.ParseToml(data))
    {
        return false;
    }
    const std::scoped_lock lock(m_mutex);
    m_locale_registry.insert_or_assign(locale.Canonical(), std::move(parsed));
    if (!m_snapshot->active_locale.Empty() && m_snapshot->active_locale.Matches(locale))
    {
        auto next = std::make_shared<LocalizationSnapshot>(*m_snapshot);
        RebuildLocaleChainLocked(*next);
        ++next->content_revision;
        m_snapshot = std::move(next);
    }
    return true;
}

bool LocalizationService::SetActiveLocale(const LocaleId& locale)
{
    if (locale.Empty())
    {
        return false;
    }
    const std::scoped_lock lock(m_mutex);
    auto next = std::make_shared<LocalizationSnapshot>(*m_snapshot);
    next->active_locale = locale;
    next->active_locale_tag = locale.Canonical();
    RebuildLocaleChainLocked(*next);
    ++next->content_revision;
    m_snapshot = std::move(next);
    return true;
}

bool LocalizationService::SetFallbackCatalog(std::string_view data)
{
    StringTable parsed;
    if (!data.empty() && !parsed.ParseToml(data))
    {
        return false;
    }
    const std::scoped_lock lock(m_mutex);
    auto next = std::make_shared<LocalizationSnapshot>(*m_snapshot);
    next->fallback_strings = std::move(parsed);
    ++next->content_revision;
    m_snapshot = std::move(next);
    return true;
}

void LocalizationService::BumpContentRevision()
{
    const std::scoped_lock lock(m_mutex);
    auto next = std::make_shared<LocalizationSnapshot>(*m_snapshot);
    ++next->content_revision;
    m_snapshot = std::move(next);
}

void LocalizationService::BumpFontRevision()
{
    const std::scoped_lock lock(m_mutex);
    auto next = std::make_shared<LocalizationSnapshot>(*m_snapshot);
    ++next->font_revision;
    m_snapshot = std::move(next);
}

std::string_view LocalizationService::Text(std::string_view id, std::string_view fallback) const
{
    const std::scoped_lock lock(m_mutex);
    return m_snapshot->Text(id, fallback);
}

std::string_view LocalizationService::TextWithLocal(std::string_view id, const StringTable& local,
                                                    std::string_view fallback) const
{
    const std::scoped_lock lock(m_mutex);
    return m_snapshot->TextWithLocal(id, local, fallback);
}

FormatResult LocalizationService::Format(std::string_view id, std::span<const FormatArg> args,
                                         std::string_view fallback) const
{
    const auto snap = Snapshot();
    const std::string_view pattern = snap->Text(id, fallback);
    return FormatMessage(pattern, snap->active_locale, args);
}

FormatResult LocalizationService::FormatWithLocal(std::string_view id, const StringTable& local,
                                                  std::span<const FormatArg> args,
                                                  std::string_view fallback) const
{
    const auto snap = Snapshot();
    const std::string_view pattern = snap->TextWithLocal(id, local, fallback);
    return FormatMessage(pattern, snap->active_locale, args);
}

bool LocalizationService::ContainsPrefix(std::string_view prefix) const
{
    const std::scoped_lock lock(m_mutex);
    return m_snapshot->ContainsPrefix(prefix);
}

bool LocalizationService::HasTranslations() const noexcept
{
    const std::scoped_lock lock(m_mutex);
    return m_snapshot->HasTranslations();
}

const BitmapFont& LocalizationService::ModFont() const noexcept
{
    const std::scoped_lock lock(m_mutex);
    return m_snapshot->mod_font;
}

const BitmapFont& LocalizationService::LocalFont() const noexcept
{
    const std::scoped_lock lock(m_mutex);
    return m_snapshot->local_font;
}

const BitmapFont& LocalizationService::LanguageFont() const noexcept
{
    const std::scoped_lock lock(m_mutex);
    return m_snapshot->language_font;
}

const OutlineFontData& LocalizationService::ModOutlineFonts() const noexcept
{
    const std::scoped_lock lock(m_mutex);
    return m_snapshot->mod_outline_fonts;
}

const OutlineFontData& LocalizationService::LocalOutlineFonts() const noexcept
{
    const std::scoped_lock lock(m_mutex);
    return m_snapshot->local_outline_fonts;
}

const OutlineFontData& LocalizationService::LanguageOutlineFonts() const noexcept
{
    const std::scoped_lock lock(m_mutex);
    return m_snapshot->language_outline_fonts;
}

std::uint64_t LocalizationService::ContentRevision() const noexcept
{
    const std::scoped_lock lock(m_mutex);
    return m_snapshot->content_revision;
}

std::uint64_t LocalizationService::FontRevision() const noexcept
{
    const std::scoped_lock lock(m_mutex);
    return m_snapshot->font_revision;
}

std::uint64_t LocalizationService::CombinedRevision() const noexcept
{
    const std::scoped_lock lock(m_mutex);
    return m_snapshot->CombinedRevision();
}

std::string_view LocalizationService::ActiveLocaleTag() const noexcept
{
    const std::scoped_lock lock(m_mutex);
    return m_snapshot->active_locale_tag;
}

bool LocalizationService::ValidateModCatalog(std::string_view data, std::string_view font,
                                             std::span<const std::string> extra_tables)
{
    StringTable candidate_strings;
    std::size_t remaining = kMaxTotalTableBytes;
    const bool base_ok = data.empty() || candidate_strings.ParseToml(data);
    BitmapFont candidate_font;
    return base_ok && candidate_strings.MergeExtraTables(extra_tables, remaining) &&
           !candidate_strings.Empty() && candidate_font.LoadHex(font);
}

} // namespace core::i18n
