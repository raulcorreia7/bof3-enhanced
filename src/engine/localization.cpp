#include "engine/localization.h"

#include "base/endian.h"
#include "base/fs.h"
#include "base/hash.h"
#include "base/log.h"
#include "base/utf8.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace ui
{
namespace
{
constexpr std::size_t kMaxTranslationBytes = 8192U;
constexpr std::size_t kMaxIdentifierBytes = 256U;
constexpr std::size_t kMaxGlyphs = 120000U;
constexpr std::size_t kMaxTables = 8192U;
constexpr std::size_t kMaxTableDepth = 8U;
constexpr std::size_t kMinHexCodepointDigits = 4U;
constexpr std::size_t kMaxHexCodepointDigits = 6U;
constexpr int kHexRadix = 16;
constexpr int kBitsPerHexDigit = 4;

void HashBytes(std::uint64_t& hash, std::string_view bytes) noexcept
{
    hash = core::Fnv1a64Update(hash,
                               {reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size()});
}

void HashU64(std::uint64_t& hash, std::uint64_t value) noexcept
{
    std::array<std::uint8_t, sizeof(value)> bytes{};
    core::WriteInt<std::uint64_t, false>(bytes.data(), value);
    hash = core::Fnv1a64Update(hash, bytes);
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

std::vector<std::filesystem::path> SortedTOMLFiles(const std::filesystem::path& directory,
                                                   std::error_code& error)
{
    constexpr int kMaxSubdirDepth = 4;
    std::vector<std::filesystem::path> files;
    if (directory.empty() || !std::filesystem::exists(directory, error) || error)
    {
        return files;
    }
    const std::filesystem::recursive_directory_iterator end;
    for (std::filesystem::recursive_directory_iterator it(directory, error); !error && it != end;
         it.increment(error))
    {
        if (it.depth() > kMaxSubdirDepth)
        {
            it.disable_recursion_pending();
            continue;
        }
        const auto& path = it->path();
        if (it->is_directory(error) || path.extension() != ".toml")
        {
            continue;
        }
        if (files.size() >= kMaxTables ||
            !std::filesystem::is_regular_file(it->symlink_status(error)) || error)
        {
            files.clear();
            return files;
        }
        files.push_back(path);
    }
    std::ranges::sort(files);
    return files;
}

std::uint64_t ComputeTableDirFingerprint(const std::filesystem::path& directory)
{
    std::uint64_t hash = core::kFnv1a64OffsetBasis;
    std::error_code ec;
    const auto files = SortedTOMLFiles(directory, ec);
    HashU64(hash, static_cast<std::uint64_t>(files.size()));
    for (const auto& path : files)
    {
        HashFileStat(hash, path);
    }
    return hash;
}

std::uint64_t ComputeLocalDirFingerprint(const std::filesystem::path& directory)
{
    std::uint64_t hash = core::kFnv1a64OffsetBasis;
    HashFileStat(hash, directory / "localization.toml");
    HashFileStat(hash, directory / "localization.hex");
    HashFileStat(hash, directory / "localization/fonts/ui.ttf");
    HashFileStat(hash, directory / "localization/fonts/ui.otf");
    HashFileStat(hash, directory / "localization/fonts/ui_bold.ttf");
    HashFileStat(hash, directory / "localization/fonts/ui_bold.otf");
    HashU64(hash, ComputeTableDirFingerprint(directory / "localization"));
    return hash;
}

std::vector<std::uint8_t> ReadBoundedBinaryFile(const std::filesystem::path& path,
                                                std::size_t limit)
{
    std::error_code ec;
    const auto status = std::filesystem::status(path, ec);
    if (ec || !std::filesystem::is_regular_file(status))
    {
        return {};
    }
    const auto size = std::filesystem::file_size(path, ec);
    if (ec || size == 0U || size > limit)
    {
        return {};
    }
    auto bytes = core::ReadFileBytes(path);
    if (!bytes || bytes->empty() || bytes->size() > limit)
    {
        return {};
    }
    return std::move(*bytes);
}

std::vector<std::uint8_t> LoadFirstOutlineFont(const std::filesystem::path& fonts_dir,
                                               std::string_view ttf_name, std::string_view otf_name)
{
    if (auto bytes =
            ReadBoundedBinaryFile(fonts_dir / ttf_name, Localization::kMaxOutlineFontBytes);
        !bytes.empty())
    {
        return bytes;
    }
    return ReadBoundedBinaryFile(fonts_dir / otf_name, Localization::kMaxOutlineFontBytes);
}

OutlineFontSet LoadLocalOutlineFonts(const std::filesystem::path& directory)
{
    const auto fonts_dir = directory / "localization/fonts";
    return OutlineFontSet{
        .regular = LoadFirstOutlineFont(fonts_dir, "ui.ttf", "ui.otf"),
        .bold = LoadFirstOutlineFont(fonts_dir, "ui_bold.ttf", "ui_bold.otf"),
    };
}

bool IsScalar(std::uint32_t cp) noexcept
{
    constexpr auto kLastScalar = 0x10FFFFU;
    constexpr auto kFirstSurrogate = 0xD800U;
    constexpr auto kLastSurrogate = 0xDFFFU;
    return cp <= kLastScalar && (cp < kFirstSurrogate || cp > kLastSurrogate);
}

template <typename UInt> bool ParseHex(std::string_view text, UInt& out)
{
    const char* begin = text.data();
    const char* end = begin + text.size();
    const auto parsed = std::from_chars(begin, end, out, kHexRadix);
    return parsed.ec == std::errc{} && parsed.ptr == end;
}

bool ParseGlyph(std::string_view line, char32_t& cp, BitmapGlyph& glyph)
{
    const auto divider = line.find(':');
    if (divider < kMinHexCodepointDigits || divider > kMaxHexCodepointDigits)
    {
        return false;
    }
    std::uint32_t scalar = 0U;
    if (!ParseHex(line.substr(0, divider), scalar) || !IsScalar(scalar))
    {
        return false;
    }
    const std::string_view pixels = line.substr(divider + 1U);
    constexpr std::size_t kNarrowRowDigits = 2U;
    constexpr std::size_t kWideRowDigits = 4U;
    if (pixels.size() != BitmapGlyph::kHeight * kNarrowRowDigits &&
        pixels.size() != BitmapGlyph::kHeight * kWideRowDigits)
    {
        return false;
    }
    const std::size_t row_digits = pixels.size() / BitmapGlyph::kHeight;
    for (std::size_t row = 0U; row < glyph.rows.size(); ++row)
    {
        if (!ParseHex(pixels.substr(row * row_digits, row_digits), glyph.rows[row]))
        {
            return false;
        }
    }
    glyph.width = static_cast<int>(row_digits) * kBitsPerHexDigit;
    cp = static_cast<char32_t>(scalar);
    return true;
}

bool ValidIdentifier(std::string_view id)
{
    return !id.empty() && id.size() <= kMaxIdentifierBytes &&
           std::ranges::all_of(id,
                               [](char c)
                               {
                                   return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                                          c == '.' || c == '_' || c == '-';
                               });
}

bool ValidTranslation(std::string_view text)
{
    if (text.empty() || text.size() > kMaxTranslationBytes)
    {
        return false;
    }
    std::size_t pos = 0U;
    while (pos < text.size())
    {
        const std::size_t start = pos;
        const char32_t cp = core::NextUTF8Codepoint(text, pos);
        constexpr auto kDelete = 0x7FU;
        constexpr auto kLastControl = 0x9FU;
        if (!IsScalar(static_cast<std::uint32_t>(cp)) || cp < U' ' ||
            (cp >= kDelete && cp <= kLastControl) ||
            (cp == core::kReplacementCodepoint && pos - start == 1U))
        {
            return false;
        }
    }
    return true;
}

std::optional<std::string> ReadBoundedFile(const std::filesystem::path& path, std::size_t limit)
{
    std::error_code err;
    const auto status = std::filesystem::status(path, err);
    if (status.type() == std::filesystem::file_type::not_found)
    {
        return std::nullopt;
    }
    if (err || !std::filesystem::is_regular_file(status) ||
        std::filesystem::file_size(path, err) > limit || err)
    {
        core::Log::Warn("localization", "Cannot read {} as a bounded regular file", path.string());
        return std::nullopt;
    }
    const auto file = core::OpenFile(path, "rb");
    if (!file)
    {
        core::Log::Warn("localization", "Cannot open {}", path.string());
        return std::nullopt;
    }
    std::string data(limit + 1U, '\0');
    const auto bytes = std::fread(data.data(), 1U, data.size(), file.get());
    if (bytes > limit || std::ferror(file.get()) != 0)
    {
        core::Log::Warn("localization", "Cannot read {} within the size limit", path.string());
        return std::nullopt;
    }
    data.resize(bytes);
    return data;
}

std::string JoinTableKey(std::string_view prefix, std::string_view key)
{
    if (prefix.empty())
    {
        return std::string(key);
    }
    std::string full_key;
    full_key.reserve(prefix.size() + 1U + key.size());
    full_key.append(prefix);
    full_key.push_back('.');
    full_key.append(key);
    return full_key;
}

using CatalogMap = std::map<std::string, std::string, std::less<>>;

bool FlattenTable(const toml::table& table, std::string_view prefix, std::size_t depth,
                  CatalogMap& out);

bool InsertTableEntry(std::string full_key, const toml::node& value, std::size_t depth,
                      CatalogMap& out)
{
    if (const auto* nested = value.as_table())
    {
        return FlattenTable(*nested, full_key, depth + 1U, out);
    }
    const auto* translated = value.as_string();
    if (translated == nullptr || !Localization::ValidEntry(full_key, translated->get()))
    {
        return false;
    }
    return out.try_emplace(std::move(full_key), translated->get()).second;
}

bool FlattenTable(const toml::table& table, std::string_view prefix, std::size_t depth,
                  CatalogMap& out)
{
    if (depth > kMaxTableDepth)
    {
        return false;
    }
    for (const auto& [key, value] : table)
    {
        if (!InsertTableEntry(JoinTableKey(prefix, key.str()), value, depth, out))
        {
            return false;
        }
    }
    return true;
}

bool HasValidSchemaVersion(const toml::table& parsed) noexcept
{
    return parsed["version"].value_exact<std::int64_t>() == Localization::kVersion ||
           parsed["schema"].value_exact<std::int64_t>() == Localization::kVersion ||
           parsed["schema_version"].value_exact<std::int64_t>() == Localization::kVersion;
}

bool ParseCatalogRoot(const toml::table& parsed, CatalogMap& out)
{
    constexpr std::array<std::string_view, 3> kDomainRoots{"game", "master", "area"};
    bool found_any_table = false;
    if (const auto* strings = parsed["strings"].as_table())
    {
        found_any_table = true;
        if (!FlattenTable(*strings, {}, 0U, out))
        {
            return false;
        }
    }
    for (const std::string_view root : kDomainRoots)
    {
        const auto* node = parsed.get(root);
        if (node == nullptr)
        {
            continue;
        }
        const auto* subtable = node->as_table();
        if (subtable == nullptr || !FlattenTable(*subtable, root, 0U, out))
        {
            return false;
        }
        found_any_table = true;
    }
    return found_any_table;
}

} // namespace

bool BitmapFont::LoadHex(std::string_view data)
{
    if (data.size() > Localization::kMaxFontBytes)
    {
        return false;
    }
    std::array<BitmapGlyph, kAsciiCount> ascii_glyphs{};
    std::vector<std::pair<char32_t, BitmapGlyph>> extra_glyphs;
    std::size_t glyph_count = 0U;
    while (!data.empty())
    {
        const auto newline = data.find('\n');
        auto line = data.substr(0, newline);
        data.remove_prefix(newline == std::string_view::npos ? data.size() : newline + 1U);
        if (line.ends_with('\r'))
        {
            line.remove_suffix(1U);
        }
        if (line.empty() || line.starts_with('#'))
        {
            continue;
        }
        char32_t cp = U'\0';
        BitmapGlyph glyph;
        if (glyph_count >= kMaxGlyphs || !ParseGlyph(line, cp, glyph))
        {
            return false;
        }
        if (cp < kAsciiCount)
        {
            if (ascii_glyphs[cp].width != 0)
            {
                return false;
            }
            ascii_glyphs[cp] = glyph;
        }
        else
        {
            extra_glyphs.emplace_back(cp, glyph);
        }
        ++glyph_count;
    }
    std::ranges::sort(extra_glyphs, {}, &std::pair<char32_t, BitmapGlyph>::first);
    if (std::ranges::adjacent_find(extra_glyphs, {}, &std::pair<char32_t, BitmapGlyph>::first) !=
        extra_glyphs.end())
    {
        return false;
    }
    m_ascii_glyphs = ascii_glyphs;
    m_extra_glyphs = std::move(extra_glyphs);
    m_glyph_count = glyph_count;
    return true;
}

const BitmapGlyph* BitmapFont::Find(char32_t cp) const noexcept
{
    if (cp < kAsciiCount)
    {
        return m_ascii_glyphs[cp].width != 0 ? &m_ascii_glyphs[cp] : nullptr;
    }
    const auto found =
        std::ranges::lower_bound(m_extra_glyphs, cp, {}, &std::pair<char32_t, BitmapGlyph>::first);
    return (found != m_extra_glyphs.end() && found->first == cp) ? &found->second : nullptr;
}

struct LocalizationLayers::Impl
{
    CatalogMap script_strings;
    CatalogMap language_strings;
    BitmapFont language_font;
    OutlineFontSet language_outline_fonts;
    std::string language_base_data;
    std::vector<std::string> language_base_tables;
    std::filesystem::path language_tables_dir;
    std::uint64_t language_tables_fingerprint = 0U;
    CatalogMap mod_strings;
    BitmapFont mod_font;
    OutlineFontSet mod_outline_fonts;
    std::uint64_t revision = 0U;

    [[nodiscard]] std::string_view TextWithLocal(std::string_view id, const CatalogMap& local,
                                                 std::string_view fallback) const;
};

struct Localization::Impl
{
    bool LoadTables(const std::filesystem::path& directory);
    bool MergeCatalog(std::string_view data, std::size_t& remaining, bool require_empty_overlap);
    bool MergeTableFile(const std::filesystem::path& path, std::size_t& remaining,
                        bool allow_override);
    bool MergeExtraTables(std::span<const std::string> extra_tables, std::size_t& remaining);

    std::shared_ptr<LocalizationLayers> layers;
    CatalogMap strings;
    BitmapFont font;
    OutlineFontSet outline_fonts;
    std::filesystem::path watch_directory;
    std::uint64_t dir_fingerprint = 0U;
};

LocalizationLayers::LocalizationLayers() : m_impl(std::make_unique<Impl>()) {}

LocalizationLayers::~LocalizationLayers() = default;

void LocalizationLayers::BumpRevision() noexcept
{
    ++m_impl->revision;
}

const BitmapFont& LocalizationLayers::ModFont() const noexcept
{
    return m_impl->mod_font;
}

const BitmapFont& LocalizationLayers::LanguageFont() const noexcept
{
    return m_impl->language_font;
}

const OutlineFontSet& LocalizationLayers::ModOutlineFonts() const noexcept
{
    return m_impl->mod_outline_fonts;
}

const OutlineFontSet& LocalizationLayers::LanguageOutlineFonts() const noexcept
{
    return m_impl->language_outline_fonts;
}

std::uint64_t LocalizationLayers::FontRevision() const noexcept
{
    return m_impl->revision;
}

Localization::Localization() : m_impl(std::make_unique<Impl>())
{
    m_impl->layers = std::make_shared<LocalizationLayers>();
}

Localization::Localization(std::shared_ptr<LocalizationLayers> layers)
    : m_impl(std::make_unique<Impl>())
{
    m_impl->layers = layers ? std::move(layers) : std::make_shared<LocalizationLayers>();
}

Localization::~Localization() = default;

Localization::Localization(Localization&&) noexcept = default;
Localization& Localization::operator=(Localization&&) noexcept = default;

std::shared_ptr<LocalizationLayers> Localization::Layers() const noexcept
{
    return m_impl->layers;
}

void Localization::BindLayers(std::shared_ptr<LocalizationLayers> layers)
{
    m_impl->layers = layers ? std::move(layers) : std::make_shared<LocalizationLayers>();
}

void Localization::SetScriptCatalog(Catalog catalog)
{
    m_impl->layers->SetScriptCatalog(std::move(catalog));
}

bool Localization::ApplyModCatalog(std::string_view data, std::string_view font,
                                   std::span<const std::string> extra_tables,
                                   OutlineFontSet outline_fonts)
{
    return m_impl->layers->ApplyModCatalog(data, font, extra_tables, std::move(outline_fonts));
}

void Localization::SetModOutlineFonts(OutlineFontSet outline_fonts)
{
    m_impl->layers->SetModOutlineFonts(std::move(outline_fonts));
}

bool Localization::ApplyLanguage(std::string_view data, std::string_view font,
                                 const std::filesystem::path& directory,
                                 std::span<const std::string> extra_tables,
                                 OutlineFontSet outline_fonts)
{
    return m_impl->layers->ApplyLanguage(data, font, directory, extra_tables,
                                         std::move(outline_fonts));
}

bool Localization::PollLanguageTablesReload()
{
    return m_impl->layers->PollLanguageTablesReload();
}

const BitmapFont& Localization::ModFont() const noexcept
{
    return m_impl->layers->ModFont();
}

const BitmapFont& Localization::LanguageFont() const noexcept
{
    return m_impl->layers->LanguageFont();
}

std::uint64_t Localization::FontRevision() const noexcept
{
    return m_impl->layers->FontRevision();
}

const BitmapFont& Localization::Font() const noexcept
{
    return m_impl->font;
}

const OutlineFontSet& Localization::OutlineFonts() const noexcept
{
    return m_impl->outline_fonts;
}

bool Localization::LoadCatalog(std::string_view data)
{
    if (data.size() > kMaxCatalogBytes)
    {
        return false;
    }
    const auto parsed = toml::parse(data);
    if (!parsed || !HasValidSchemaVersion(parsed))
    {
        return false;
    }
    CatalogMap strings;
    if (!ParseCatalogRoot(parsed, strings))
    {
        return false;
    }
    m_impl->strings = std::move(strings);
    return true;
}

bool Localization::Impl::MergeCatalog(std::string_view data, std::size_t& remaining,
                                      bool require_empty_overlap)
{
    if (data.size() > remaining || data.size() > kMaxCatalogBytes)
    {
        return false;
    }
    Localization table;
    if (!table.LoadCatalog(data))
    {
        return false;
    }
    remaining -= data.size();
    for (auto& [key, value] : table.m_impl->strings)
    {
        auto [it, inserted] = strings.try_emplace(key, std::move(value));
        if (!inserted)
        {
            if (require_empty_overlap)
            {
                return false;
            }
            it->second = std::move(value);
        }
    }
    return true;
}

bool Localization::Impl::MergeExtraTables(std::span<const std::string> extra_tables,
                                          std::size_t& remaining)
{
    for (const std::string& table_text : extra_tables)
    {
        if (!MergeCatalog(table_text, remaining, true))
        {
            return false;
        }
    }
    return true;
}

bool Localization::Impl::MergeTableFile(const std::filesystem::path& path, std::size_t& remaining,
                                        bool allow_override)
{
    const auto data = ReadBoundedFile(path, std::min(remaining, kMaxCatalogBytes));
    if (!data)
    {
        return false;
    }
    return MergeCatalog(*data, remaining, !allow_override);
}

bool Localization::Impl::LoadTables(const std::filesystem::path& directory)
{
    if (directory.empty())
    {
        return true;
    }
    std::error_code error;
    const auto files = SortedTOMLFiles(directory, error);
    if (error)
    {
        return false;
    }
    std::size_t remaining = kMaxTotalTableBytes;
    for (const auto& path : files)
    {
        if (!MergeTableFile(path, remaining, false))
        {
            return false;
        }
    }
    return true;
}

void Localization::LoadFromDirectory(const std::filesystem::path& directory)
{
    m_impl->watch_directory = directory;
    m_impl->dir_fingerprint = ComputeLocalDirFingerprint(directory);
    Localization candidate;
    const auto catalog_path = directory / "localization.toml";
    if (const auto catalog = ReadBoundedFile(catalog_path, kMaxCatalogBytes);
        catalog && !candidate.LoadCatalog(*catalog))
    {
        core::Log::Warn("localization", "Invalid catalog {}", catalog_path.string());
    }
    std::error_code ec;
    const auto table_files = SortedTOMLFiles(directory / "localization", ec);
    std::size_t remaining = kMaxTotalTableBytes;
    for (const auto& path : table_files)
    {
        if (!candidate.m_impl->MergeTableFile(path, remaining, true))
        {
            core::Log::Warn("localization", "Invalid table {}", path.string());
        }
    }
    const auto font_path = directory / "localization.hex";
    if (const auto font = ReadBoundedFile(font_path, kMaxFontBytes);
        font && !candidate.m_impl->font.LoadHex(*font))
    {
        core::Log::Warn("localization", "Invalid bitmap font {}", font_path.string());
    }
    candidate.m_impl->outline_fonts = LoadLocalOutlineFonts(directory);
    m_impl->strings = std::move(candidate.m_impl->strings);
    m_impl->font = std::move(candidate.m_impl->font);
    m_impl->outline_fonts = std::move(candidate.m_impl->outline_fonts);
    m_impl->layers->BumpRevision();
}

namespace
{

bool ReloadCandidateCatalog(const std::filesystem::path& watch_dir, Localization& candidate)
{
    const auto catalog_path = watch_dir / "localization.toml";
    if (const auto catalog = ReadBoundedFile(catalog_path, Localization::kMaxCatalogBytes);
        catalog && !candidate.LoadCatalog(*catalog))
    {
        core::Log::Warn("localization", "Keeping active catalog; invalid reload of {}",
                        catalog_path.string());
        return false;
    }
    return true;
}

} // namespace

bool Localization::PollDirectoryReload()
{
    if (m_impl->watch_directory.empty())
    {
        return false;
    }
    const std::uint64_t next_fp = ComputeLocalDirFingerprint(m_impl->watch_directory);
    if (next_fp == m_impl->dir_fingerprint)
    {
        return false;
    }
    m_impl->dir_fingerprint = next_fp;
    Localization candidate;
    if (!ReloadCandidateCatalog(m_impl->watch_directory, candidate))
    {
        return false;
    }
    std::error_code ec;
    const auto table_files = SortedTOMLFiles(m_impl->watch_directory / "localization", ec);
    if (ec)
    {
        return false;
    }
    std::size_t remaining = kMaxTotalTableBytes;
    for (const auto& path : table_files)
    {
        if (!candidate.m_impl->MergeTableFile(path, remaining, true))
        {
            core::Log::Warn("localization", "Keeping active catalog; invalid reload of {}",
                            path.string());
            return false;
        }
    }
    const auto font_path = m_impl->watch_directory / "localization.hex";
    if (const auto font = ReadBoundedFile(font_path, kMaxFontBytes);
        font && !candidate.m_impl->font.LoadHex(*font))
    {
        core::Log::Warn("localization", "Keeping active bitmap font; invalid reload of {}",
                        font_path.string());
        return false;
    }
    candidate.m_impl->outline_fonts = LoadLocalOutlineFonts(m_impl->watch_directory);
    m_impl->strings = std::move(candidate.m_impl->strings);
    m_impl->font = std::move(candidate.m_impl->font);
    m_impl->outline_fonts = std::move(candidate.m_impl->outline_fonts);
    m_impl->layers->BumpRevision();
    core::Log::Info("localization", "Reloaded local translations from {}",
                    m_impl->watch_directory.string());
    return true;
}

bool Localization::ValidateModCatalog(std::string_view data, std::string_view font,
                                      std::span<const std::string> extra_tables)
{
    Localization candidate;
    std::size_t remaining = kMaxTotalTableBytes;
    const bool base_ok = data.empty() || candidate.LoadCatalog(data);
    return base_ok && candidate.m_impl->MergeExtraTables(extra_tables, remaining) &&
           !candidate.m_impl->strings.empty() && candidate.m_impl->font.LoadHex(font);
}

bool LocalizationLayers::ApplyModCatalog(std::string_view data, std::string_view font,
                                         std::span<const std::string> extra_tables,
                                         OutlineFontSet outline_fonts)
{
    Localization candidate;
    std::size_t remaining = Localization::kMaxTotalTableBytes;
    const bool has_catalog = !data.empty() || !extra_tables.empty();
    if (has_catalog && ((!data.empty() && !candidate.LoadCatalog(data)) ||
                        !candidate.m_impl->MergeExtraTables(extra_tables, remaining) ||
                        candidate.m_impl->strings.empty()))
    {
        return false;
    }
    if ((!font.empty() && !has_catalog) || !candidate.m_impl->font.LoadHex(font))
    {
        return false;
    }
    m_impl->mod_strings = std::move(candidate.m_impl->strings);
    m_impl->mod_font = std::move(candidate.m_impl->font);
    m_impl->mod_outline_fonts = std::move(outline_fonts);
    ++m_impl->revision;
    return true;
}

void LocalizationLayers::SetModOutlineFonts(OutlineFontSet outline_fonts)
{
    m_impl->mod_outline_fonts = std::move(outline_fonts);
    ++m_impl->revision;
}

bool LocalizationLayers::ApplyLanguage(std::string_view data, std::string_view font,
                                       const std::filesystem::path& directory,
                                       std::span<const std::string> extra_tables,
                                       OutlineFontSet outline_fonts)
{
    Localization candidate;
    std::size_t remaining = Localization::kMaxTotalTableBytes;
    if ((!data.empty() && !candidate.LoadCatalog(data)) ||
        !candidate.m_impl->MergeExtraTables(extra_tables, remaining) ||
        !candidate.m_impl->font.LoadHex(font))
    {
        return false;
    }
    if (!candidate.m_impl->LoadTables(directory))
    {
        core::Log::Warn("localization", "Invalid or duplicate text tables in {}",
                        directory.string());
        return false;
    }
    m_impl->language_strings = std::move(candidate.m_impl->strings);
    m_impl->language_font = std::move(candidate.m_impl->font);
    m_impl->language_outline_fonts = std::move(outline_fonts);
    m_impl->language_base_data.assign(data);
    m_impl->language_base_tables.assign(extra_tables.begin(), extra_tables.end());
    m_impl->language_tables_dir = directory;
    m_impl->language_tables_fingerprint = ComputeTableDirFingerprint(directory);
    ++m_impl->revision;
    return true;
}

bool LocalizationLayers::PollLanguageTablesReload()
{
    if (m_impl->language_tables_dir.empty())
    {
        return false;
    }
    const std::uint64_t next_fp = ComputeTableDirFingerprint(m_impl->language_tables_dir);
    if (next_fp == m_impl->language_tables_fingerprint)
    {
        return false;
    }
    m_impl->language_tables_fingerprint = next_fp;
    Localization candidate;
    std::size_t remaining = Localization::kMaxTotalTableBytes;
    if ((!m_impl->language_base_data.empty() &&
         !candidate.LoadCatalog(m_impl->language_base_data)) ||
        !candidate.m_impl->MergeExtraTables(m_impl->language_base_tables, remaining) ||
        !candidate.m_impl->LoadTables(m_impl->language_tables_dir))
    {
        core::Log::Warn("localization", "Keeping active language tables; invalid reload in {}",
                        m_impl->language_tables_dir.string());
        return false;
    }
    m_impl->language_strings = std::move(candidate.m_impl->strings);
    ++m_impl->revision;
    core::Log::Info("localization", "Reloaded language tables from {}",
                    m_impl->language_tables_dir.string());
    return true;
}

bool Localization::ValidEntry(std::string_view id, std::string_view value)
{
    return ValidIdentifier(id) && ValidTranslation(value);
}

void LocalizationLayers::SetScriptCatalog(Catalog catalog)
{
    m_impl->script_strings.clear();
    for (auto& [key, value] : catalog)
    {
        m_impl->script_strings.insert_or_assign(std::move(key), std::move(value));
    }
    ++m_impl->revision;
}

std::string_view LocalizationLayers::Text(std::string_view id, std::string_view fallback) const
{
    if (const auto script = m_impl->script_strings.find(id); script != m_impl->script_strings.end())
    {
        return script->second;
    }
    if (const auto mod = m_impl->mod_strings.find(id); mod != m_impl->mod_strings.end())
    {
        return mod->second;
    }
    const auto language = m_impl->language_strings.find(id);
    return language == m_impl->language_strings.end() ? fallback : language->second;
}

std::string_view LocalizationLayers::Impl::TextWithLocal(std::string_view id,
                                                         const CatalogMap& local,
                                                         std::string_view fallback) const
{
    if (const auto script = script_strings.find(id); script != script_strings.end())
    {
        return script->second;
    }
    if (const auto mod = mod_strings.find(id); mod != mod_strings.end())
    {
        return mod->second;
    }
    if (const auto found = local.find(id); found != local.end())
    {
        return found->second;
    }
    const auto language = language_strings.find(id);
    return language == language_strings.end() ? fallback : language->second;
}

bool LocalizationLayers::ContainsPrefix(std::string_view prefix) const
{
    const auto contains = [prefix](const CatalogMap& strings)
    {
        const auto first = strings.lower_bound(prefix);
        return first != strings.end() && first->first.starts_with(prefix);
    };
    return contains(m_impl->script_strings) || contains(m_impl->language_strings) ||
           contains(m_impl->mod_strings);
}

bool LocalizationLayers::HasTranslations() const noexcept
{
    return !m_impl->script_strings.empty() || !m_impl->mod_strings.empty() ||
           !m_impl->language_strings.empty();
}

std::string_view Localization::Text(std::string_view id, std::string_view fallback) const
{
    return m_impl->layers->m_impl->TextWithLocal(id, m_impl->strings, fallback);
}

bool Localization::ContainsPrefix(std::string_view prefix) const
{
    const auto first = m_impl->strings.lower_bound(prefix);
    const bool local_match = first != m_impl->strings.end() && first->first.starts_with(prefix);
    return local_match || m_impl->layers->ContainsPrefix(prefix);
}

bool Localization::HasTranslations() const noexcept
{
    return !m_impl->strings.empty() || m_impl->layers->HasTranslations();
}

std::span<const std::uint8_t> Localization::ResolveOutlineFontRegular() const noexcept
{
    if (!m_impl->layers->ModOutlineFonts().regular.empty())
    {
        return m_impl->layers->ModOutlineFonts().regular;
    }
    if (!m_impl->outline_fonts.regular.empty())
    {
        return m_impl->outline_fonts.regular;
    }
    return m_impl->layers->LanguageOutlineFonts().regular;
}

std::span<const std::uint8_t> Localization::ResolveOutlineFontBold() const noexcept
{
    if (!m_impl->layers->ModOutlineFonts().bold.empty())
    {
        return m_impl->layers->ModOutlineFonts().bold;
    }
    if (!m_impl->outline_fonts.bold.empty())
    {
        return m_impl->outline_fonts.bold;
    }
    return m_impl->layers->LanguageOutlineFonts().bold;
}

} // namespace ui
