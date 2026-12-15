#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <string_view>

namespace engine::ui
{

struct BitmapGlyph
{
    static constexpr std::size_t kHeight = 16U;
    std::array<std::uint16_t, kHeight> rows{};
    int width = 0;
};

class BitmapFont
{
public:
    [[nodiscard]] bool LoadHex(std::string_view data);
    [[nodiscard]] const BitmapGlyph* Find(char32_t cp) const noexcept;

private:
    std::map<char32_t, BitmapGlyph> m_glyphs;
};

class Localization
{
public:
    static constexpr int kVersion = 1;
    static constexpr std::size_t kMaxCatalogBytes = 256U * 1024U;

    [[nodiscard]] bool LoadCatalog(std::string_view data);
    void LoadFromDirectory(const std::filesystem::path& directory);

    using Catalog = std::map<std::string, std::string, std::less<>>;
    [[nodiscard]] static bool ValidEntry(std::string_view id, std::string_view value);
    static void SetScriptCatalog(Catalog catalog);

    [[nodiscard]] static bool ValidateModCatalog(std::string_view data, std::string_view font = {});
    // An empty payload clears the active mod and restores the local catalog.
    [[nodiscard]] static bool ApplyModCatalog(std::string_view data, std::string_view font = {});

    [[nodiscard]] static bool ApplyLanguage(std::string_view data, std::string_view font,
                                            const std::filesystem::path& directory = {});

    [[nodiscard]] static const BitmapFont& ModFont() noexcept { return s_mod_font; }

    [[nodiscard]] static const BitmapFont& LanguageFont() noexcept { return s_language_font; }

    [[nodiscard]] static std::uint64_t FontRevision() noexcept { return s_revision; }

    [[nodiscard]] std::string_view Text(std::string_view id, std::string_view fallback) const;

    [[nodiscard]] bool ContainsPrefix(std::string_view prefix) const;
    [[nodiscard]] bool HasTranslations() const noexcept;

    [[nodiscard]] const BitmapFont& Font() const noexcept { return m_font; }

private:
    bool LoadTables(const std::filesystem::path& directory);
    bool MergeTableFile(const std::filesystem::path& path, std::size_t& remaining);
    static Catalog s_script_strings;
    static Catalog s_language_strings;
    static BitmapFont s_language_font;
    static Catalog s_mod_strings;
    static BitmapFont s_mod_font;
    static std::uint64_t s_revision;
    Catalog m_strings;
    BitmapFont m_font;
};

} // namespace engine::ui
