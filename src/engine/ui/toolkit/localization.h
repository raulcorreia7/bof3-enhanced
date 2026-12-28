#pragma once

#include "sdk/runtime/mod_ui.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ui
{

using OutlineFontSet = runtime::OutlineFontSet;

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

class LocalizationLayers final : public runtime::IModLocalization
{
public:
    using Catalog = runtime::LocalizationCatalog;

    LocalizationLayers() noexcept;
    ~LocalizationLayers() override;

    LocalizationLayers(const LocalizationLayers&) = delete;
    LocalizationLayers& operator=(const LocalizationLayers&) = delete;
    LocalizationLayers(LocalizationLayers&&) = delete;
    LocalizationLayers& operator=(LocalizationLayers&&) = delete;

    void SetScriptCatalog(Catalog catalog) override;
    // An empty payload clears the active mod and restores the local catalog.
    [[nodiscard]] bool ApplyModCatalog(std::string_view data, std::string_view font = {},
                                       std::span<const std::string> extra_tables = {},
                                       OutlineFontSet outline_fonts = {}) override;
    void SetModOutlineFonts(OutlineFontSet outline_fonts) override;
    [[nodiscard]] bool ApplyLanguage(std::string_view data, std::string_view font,
                                     const std::filesystem::path& directory = {},
                                     std::span<const std::string> extra_tables = {},
                                     OutlineFontSet outline_fonts = {}) override;
    [[nodiscard]] bool PollLanguageTablesReload();

    void BumpRevision() noexcept;

    [[nodiscard]] std::string_view Text(std::string_view id,
                                        std::string_view fallback) const override;
    [[nodiscard]] bool ContainsPrefix(std::string_view prefix) const;
    [[nodiscard]] bool HasTranslations() const noexcept;

    [[nodiscard]] const BitmapFont& ModFont() const noexcept;
    [[nodiscard]] const BitmapFont& LanguageFont() const noexcept;
    [[nodiscard]] const OutlineFontSet& ModOutlineFonts() const noexcept;
    [[nodiscard]] const OutlineFontSet& LanguageOutlineFonts() const noexcept;
    [[nodiscard]] std::uint64_t FontRevision() const noexcept;

private:
    friend class Localization;
    struct Impl;
    Impl& EnsureImpl();
    std::unique_ptr<Impl> m_impl;
};

class Localization
{
public:
    static constexpr int kVersion = 1;
    static constexpr std::size_t kMaxCatalogBytes = runtime::kMaxLocalizationCatalogBytes;
    static constexpr std::size_t kMaxFontBytes = runtime::kMaxLocalizationFontBytes;
    static constexpr std::size_t kMaxOutlineFontBytes = runtime::kMaxLocalizationOutlineFontBytes;
    static constexpr std::size_t kMaxTotalTableBytes = runtime::kMaxLocalizationTotalTableBytes;

    using Catalog = LocalizationLayers::Catalog;

    Localization();
    explicit Localization(std::shared_ptr<LocalizationLayers> layers);
    ~Localization();

    Localization(const Localization&) = delete;
    Localization& operator=(const Localization&) = delete;
    Localization(Localization&&) noexcept;
    Localization& operator=(Localization&&) noexcept;

    [[nodiscard]] std::shared_ptr<LocalizationLayers> Layers() const noexcept;
    void BindLayers(std::shared_ptr<LocalizationLayers> layers);

    [[nodiscard]] bool LoadCatalog(std::string_view data);
    void LoadFromDirectory(const std::filesystem::path& directory);
    [[nodiscard]] bool PollDirectoryReload();

    [[nodiscard]] static bool ValidEntry(std::string_view id, std::string_view value);
    [[nodiscard]] static bool ValidateModCatalog(std::string_view data, std::string_view font = {},
                                                 std::span<const std::string> extra_tables = {});

    void SetScriptCatalog(Catalog catalog);
    [[nodiscard]] bool ApplyModCatalog(std::string_view data, std::string_view font = {},
                                       std::span<const std::string> extra_tables = {},
                                       OutlineFontSet outline_fonts = {});
    void SetModOutlineFonts(OutlineFontSet outline_fonts);
    [[nodiscard]] bool ApplyLanguage(std::string_view data, std::string_view font,
                                     const std::filesystem::path& directory = {},
                                     std::span<const std::string> extra_tables = {},
                                     OutlineFontSet outline_fonts = {});
    [[nodiscard]] bool PollLanguageTablesReload();

    [[nodiscard]] const BitmapFont& ModFont() const noexcept;
    [[nodiscard]] const BitmapFont& LanguageFont() const noexcept;
    [[nodiscard]] std::uint64_t FontRevision() const noexcept;

    [[nodiscard]] std::string_view Text(std::string_view id, std::string_view fallback) const;
    [[nodiscard]] bool ContainsPrefix(std::string_view prefix) const;
    [[nodiscard]] bool HasTranslations() const noexcept;

    [[nodiscard]] const BitmapFont& Font() const noexcept;
    [[nodiscard]] const OutlineFontSet& OutlineFonts() const noexcept;
    [[nodiscard]] std::span<const std::uint8_t> ResolveOutlineFontRegular() const noexcept;
    [[nodiscard]] std::span<const std::uint8_t> ResolveOutlineFontBold() const noexcept;

private:
    friend class LocalizationLayers;
    struct Impl;
    LocalizationLayers& EnsureLayers();
    Impl& EnsureLocal();
    std::shared_ptr<LocalizationLayers> m_layers;
    std::unique_ptr<Impl> m_local;
};

} // namespace ui
