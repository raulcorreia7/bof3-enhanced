#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ui
{

struct OutlineFontSet
{
    std::vector<std::uint8_t> regular;
    std::vector<std::uint8_t> bold;

    [[nodiscard]] bool Empty() const noexcept { return regular.empty() && bold.empty(); }
};

struct BitmapGlyph
{
    static constexpr std::size_t kHeight = 16U;
    std::array<std::uint16_t, kHeight> rows{};
    int width = 0;
};

class BitmapFont
{
public:
    static constexpr std::size_t kAsciiCount = 128U;

    [[nodiscard]] bool LoadHex(std::string_view data);
    [[nodiscard]] const BitmapGlyph* Find(char32_t cp) const noexcept;

    [[nodiscard]] bool Empty() const noexcept { return m_glyph_count == 0U; }

private:
    std::array<BitmapGlyph, kAsciiCount> m_ascii_glyphs{};
    std::vector<std::pair<char32_t, BitmapGlyph>> m_extra_glyphs;
    std::size_t m_glyph_count = 0U;
};

class LocalizationLayers final
{
public:
    using Catalog = std::map<std::string, std::string, std::less<>>;

    void SetScriptCatalog(Catalog catalog);
    // An empty payload clears the active mod and restores the local catalog.
    [[nodiscard]] bool ApplyModCatalog(std::string_view data, std::string_view font = {},
                                       std::span<const std::string> extra_tables = {},
                                       OutlineFontSet outline_fonts = {});
    void SetModOutlineFonts(OutlineFontSet outline_fonts);
    [[nodiscard]] bool ApplyLanguage(std::string_view data, std::string_view font,
                                     const std::filesystem::path& directory = {},
                                     std::span<const std::string> extra_tables = {},
                                     OutlineFontSet outline_fonts = {});
    [[nodiscard]] bool PollLanguageTablesReload();

    void BumpRevision() noexcept { ++m_revision; }

    [[nodiscard]] std::string_view Text(std::string_view id, std::string_view fallback) const;
    [[nodiscard]] std::string_view TextWithLocal(std::string_view id, const Catalog& local,
                                                 std::string_view fallback) const;
    [[nodiscard]] bool ContainsPrefix(std::string_view prefix) const;
    [[nodiscard]] bool HasTranslations() const noexcept;

    [[nodiscard]] const BitmapFont& ModFont() const noexcept { return m_mod_font; }

    [[nodiscard]] const BitmapFont& LanguageFont() const noexcept { return m_language_font; }

    [[nodiscard]] const OutlineFontSet& ModOutlineFonts() const noexcept
    {
        return m_mod_outline_fonts;
    }

    [[nodiscard]] const OutlineFontSet& LanguageOutlineFonts() const noexcept
    {
        return m_language_outline_fonts;
    }

    [[nodiscard]] std::uint64_t FontRevision() const noexcept { return m_revision; }

private:
    Catalog m_script_strings;
    Catalog m_language_strings;
    BitmapFont m_language_font;
    OutlineFontSet m_language_outline_fonts;
    std::string m_language_base_data;
    std::vector<std::string> m_language_base_tables;
    std::filesystem::path m_language_tables_dir;
    std::uint64_t m_language_tables_fingerprint = 0U;
    Catalog m_mod_strings;
    BitmapFont m_mod_font;
    OutlineFontSet m_mod_outline_fonts;
    std::uint64_t m_revision = 0U;
};

class Localization
{
public:
    static constexpr int kVersion = 1;
    static constexpr std::size_t kMaxCatalogBytes = 16UZ * 1024UZ * 1024UZ;
    static constexpr std::size_t kMaxFontBytes = 8UZ * 1024UZ * 1024UZ;
    static constexpr std::size_t kMaxOutlineFontBytes = 16UZ * 1024UZ * 1024UZ;
    static constexpr std::size_t kMaxTotalTableBytes = 64UZ * 1024UZ * 1024UZ;

    using Catalog = LocalizationLayers::Catalog;

    Localization() : m_layers(std::make_shared<LocalizationLayers>()) {}

    explicit Localization(std::shared_ptr<LocalizationLayers> layers)
        : m_layers(layers ? std::move(layers) : std::make_shared<LocalizationLayers>())
    {
    }

    [[nodiscard]] std::shared_ptr<LocalizationLayers> Layers() const noexcept { return m_layers; }

    void BindLayers(std::shared_ptr<LocalizationLayers> layers)
    {
        m_layers = layers ? std::move(layers) : std::make_shared<LocalizationLayers>();
    }

    [[nodiscard]] bool LoadCatalog(std::string_view data);
    void LoadFromDirectory(const std::filesystem::path& directory);
    [[nodiscard]] bool PollDirectoryReload();

    [[nodiscard]] static bool ValidEntry(std::string_view id, std::string_view value);
    [[nodiscard]] static bool ValidateModCatalog(std::string_view data, std::string_view font = {},
                                                 std::span<const std::string> extra_tables = {});

    void SetScriptCatalog(Catalog catalog) { m_layers->SetScriptCatalog(std::move(catalog)); }

    [[nodiscard]] bool ApplyModCatalog(std::string_view data, std::string_view font = {},
                                       std::span<const std::string> extra_tables = {},
                                       OutlineFontSet outline_fonts = {})
    {
        return m_layers->ApplyModCatalog(data, font, extra_tables, std::move(outline_fonts));
    }

    void SetModOutlineFonts(OutlineFontSet outline_fonts)
    {
        m_layers->SetModOutlineFonts(std::move(outline_fonts));
    }

    [[nodiscard]] bool ApplyLanguage(std::string_view data, std::string_view font,
                                     const std::filesystem::path& directory = {},
                                     std::span<const std::string> extra_tables = {},
                                     OutlineFontSet outline_fonts = {})
    {
        return m_layers->ApplyLanguage(data, font, directory, extra_tables,
                                       std::move(outline_fonts));
    }

    [[nodiscard]] bool PollLanguageTablesReload() { return m_layers->PollLanguageTablesReload(); }

    [[nodiscard]] const BitmapFont& ModFont() const noexcept { return m_layers->ModFont(); }

    [[nodiscard]] const BitmapFont& LanguageFont() const noexcept
    {
        return m_layers->LanguageFont();
    }

    [[nodiscard]] std::uint64_t FontRevision() const noexcept { return m_layers->FontRevision(); }

    [[nodiscard]] std::string_view Text(std::string_view id, std::string_view fallback) const;

    [[nodiscard]] bool ContainsPrefix(std::string_view prefix) const;
    [[nodiscard]] bool HasTranslations() const noexcept;

    [[nodiscard]] const BitmapFont& Font() const noexcept { return m_font; }

    [[nodiscard]] const OutlineFontSet& OutlineFonts() const noexcept { return m_outline_fonts; }

    [[nodiscard]] std::span<const std::uint8_t> ResolveOutlineFontRegular() const noexcept;
    [[nodiscard]] std::span<const std::uint8_t> ResolveOutlineFontBold() const noexcept;

private:
    friend class LocalizationLayers;
    bool LoadTables(const std::filesystem::path& directory);
    bool MergeCatalog(std::string_view data, std::size_t& remaining, bool require_empty_overlap);
    bool MergeTableFile(const std::filesystem::path& path, std::size_t& remaining,
                        bool allow_override);
    bool MergeExtraTables(std::span<const std::string> extra_tables, std::size_t& remaining);
    std::shared_ptr<LocalizationLayers> m_layers;
    Catalog m_strings;
    BitmapFont m_font;
    OutlineFontSet m_outline_fonts;
    std::filesystem::path m_watch_directory;
    std::uint64_t m_dir_fingerprint = 0U;
};

} // namespace ui
