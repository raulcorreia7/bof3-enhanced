#include "engine/localization.h"

#include "base/fs.h"
#include "base/log.h"
#include "engine/utf8.h"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace engine::ui
{
namespace
{
constexpr std::size_t kKibibyte = 1024U;
constexpr std::size_t kMaxFontBytes = 8U * kKibibyte * kKibibyte;
constexpr std::size_t kMaxTranslationBytes = 1024U;
constexpr std::size_t kMaxIdentifierBytes = 128U;
constexpr std::size_t kMaxGlyphs = 120000U;
constexpr std::size_t kMinHexCodepointDigits = 4U;
constexpr std::size_t kMaxHexCodepointDigits = 6U;
constexpr int kHexRadix = 16;
constexpr int kBitsPerHexDigit = 4;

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
        const char32_t cp = NextUtf8Codepoint(text, pos);
        constexpr auto kDelete = 0x7FU;
        constexpr auto kLastControl = 0x9FU;
        if (!IsScalar(static_cast<std::uint32_t>(cp)) || cp < U' ' ||
            (cp >= kDelete && cp <= kLastControl) ||
            (cp == kReplacementCodepoint && pos - start == 1U))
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
} // namespace

bool BitmapFont::LoadHex(std::string_view data)
{
    if (data.size() > kMaxFontBytes)
    {
        return false;
    }
    decltype(m_glyphs) glyphs;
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
        if (glyphs.size() >= kMaxGlyphs || !ParseGlyph(line, cp, glyph) ||
            !glyphs.try_emplace(cp, glyph).second)
        {
            return false;
        }
    }
    m_glyphs = std::move(glyphs);
    return true;
}

const BitmapGlyph* BitmapFont::Find(char32_t cp) const noexcept
{
    const auto found = m_glyphs.find(cp);
    return found == m_glyphs.end() ? nullptr : &found->second;
}

bool Localization::LoadCatalog(std::string_view data)
{
    if (data.size() > kMaxCatalogBytes)
    {
        return false;
    }
    const auto parsed = toml::parse(data);
    if (!parsed)
    {
        return false;
    }
    const bool ok_version = parsed["version"].value_exact<std::int64_t>() == kVersion ||
                            parsed["schema"].value_exact<std::int64_t>() == kVersion ||
                            parsed["schema_version"].value_exact<std::int64_t>() == kVersion;
    if (!ok_version)
    {
        return false;
    }
    const auto* entries = parsed["strings"].as_table();
    if (entries == nullptr)
    {
        return false;
    }
    decltype(m_strings) strings;
    for (const auto& [key, value] : *entries)
    {
        const auto* translated = value.as_string();
        if (translated == nullptr || !ValidEntry(key.str(), translated->get()))
        {
            return false;
        }
        strings.emplace(key.str(), translated->get());
    }
    m_strings = std::move(strings);
    return true;
}

void Localization::LoadFromDirectory(const std::filesystem::path& directory)
{
    m_strings.clear();
    m_font = {};
    const auto catalog_path = directory / "localization.toml";
    if (const auto catalog = ReadBoundedFile(catalog_path, kMaxCatalogBytes);
        catalog && !LoadCatalog(*catalog))
    {
        core::Log::Warn("localization", "Invalid catalog {}", catalog_path.string());
    }
    const auto font_path = directory / "localization.hex";
    if (const auto font = ReadBoundedFile(font_path, kMaxFontBytes); font && !m_font.LoadHex(*font))
    {
        core::Log::Warn("localization", "Invalid bitmap font {}", font_path.string());
    }
}

bool Localization::ValidateModCatalog(std::string_view data, std::string_view font)
{
    Localization candidate;
    return candidate.LoadCatalog(data) && !candidate.m_strings.empty() &&
           candidate.m_font.LoadHex(font);
}

bool LocalizationLayers::ApplyModCatalog(std::string_view data, std::string_view font)
{
    Localization candidate;
    if (!data.empty() && (!candidate.LoadCatalog(data) || candidate.m_strings.empty()))
    {
        return false;
    }
    if ((!font.empty() && data.empty()) || !candidate.m_font.LoadHex(font))
    {
        return false;
    }
    m_mod_strings = std::move(candidate.m_strings);
    m_mod_font = std::move(candidate.m_font);
    ++m_revision;
    return true;
}

bool Localization::MergeTableFile(const std::filesystem::path& path, std::size_t& remaining)
{
    const auto data = ReadBoundedFile(path, std::min(remaining, kMaxCatalogBytes));
    Localization table;
    if (!data || !table.LoadCatalog(*data))
    {
        return false;
    }
    remaining -= data->size();
    m_strings.merge(table.m_strings);
    return table.m_strings.empty();
}

bool Localization::LoadTables(const std::filesystem::path& directory)
{
    if (directory.empty())
    {
        return true;
    }
    std::error_code error;
    if (!std::filesystem::exists(directory, error))
    {
        return !error;
    }
    constexpr std::size_t kMaxTables = 1024;
    constexpr std::size_t kMaxTotal = 32U * kKibibyte * kKibibyte;
    std::size_t remaining = kMaxTotal;
    std::size_t count = 0;
    const std::filesystem::directory_iterator end;
    for (std::filesystem::directory_iterator it(directory, error); !error && it != end;
         it.increment(error))
    {
        const auto& path = it->path();
        if (path.extension() != ".toml")
        {
            continue;
        }
        if (++count > kMaxTables || !std::filesystem::is_regular_file(it->symlink_status(error)))
        {
            return false;
        }
        if (!MergeTableFile(path, remaining))
        {
            return false;
        }
    }
    return !error;
}

bool LocalizationLayers::ApplyLanguage(std::string_view data, std::string_view font,
                                       const std::filesystem::path& directory)
{
    Localization candidate;
    if ((!data.empty() && !candidate.LoadCatalog(data)) || !candidate.m_font.LoadHex(font))
    {
        return false;
    }
    if (!candidate.LoadTables(directory))
    {
        core::Log::Warn("localization", "Invalid or duplicate text tables in {}",
                        directory.string());
        return false;
    }
    m_language_strings = std::move(candidate.m_strings);
    m_language_font = std::move(candidate.m_font);
    ++m_revision;
    return true;
}

bool Localization::ValidEntry(std::string_view id, std::string_view value)
{
    return ValidIdentifier(id) && ValidTranslation(value);
}

void LocalizationLayers::SetScriptCatalog(Catalog catalog)
{
    m_script_strings = std::move(catalog);
    ++m_revision;
}

std::string_view LocalizationLayers::Text(std::string_view id, std::string_view fallback) const
{
    if (const auto script = m_script_strings.find(id); script != m_script_strings.end())
    {
        return script->second;
    }
    if (const auto mod = m_mod_strings.find(id); mod != m_mod_strings.end())
    {
        return mod->second;
    }
    const auto language = m_language_strings.find(id);
    return language == m_language_strings.end() ? fallback : language->second;
}

std::string_view LocalizationLayers::TextWithLocal(std::string_view id, const Catalog& local,
                                                   std::string_view fallback) const
{
    if (const auto script = m_script_strings.find(id); script != m_script_strings.end())
    {
        return script->second;
    }
    if (const auto mod = m_mod_strings.find(id); mod != m_mod_strings.end())
    {
        return mod->second;
    }
    if (const auto found = local.find(id); found != local.end())
    {
        return found->second;
    }
    const auto language = m_language_strings.find(id);
    return language == m_language_strings.end() ? fallback : language->second;
}

bool LocalizationLayers::ContainsPrefix(std::string_view prefix) const
{
    const auto contains = [prefix](const Catalog& strings)
    {
        const auto first = strings.lower_bound(prefix);
        return first != strings.end() && first->first.starts_with(prefix);
    };
    return contains(m_script_strings) || contains(m_language_strings) || contains(m_mod_strings);
}

bool LocalizationLayers::HasTranslations() const noexcept
{
    return !m_script_strings.empty() || !m_mod_strings.empty() || !m_language_strings.empty();
}

std::string_view Localization::Text(std::string_view id, std::string_view fallback) const
{
    return m_layers->TextWithLocal(id, m_strings, fallback);
}

bool Localization::ContainsPrefix(std::string_view prefix) const
{
    const auto first = m_strings.lower_bound(prefix);
    const bool local_match = first != m_strings.end() && first->first.starts_with(prefix);
    return local_match || m_layers->ContainsPrefix(prefix);
}

bool Localization::HasTranslations() const noexcept
{
    return !m_strings.empty() || m_layers->HasTranslations();
}

} // namespace engine::ui
