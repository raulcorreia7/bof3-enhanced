#include "engine/ui/toolkit/localization.h"

#include "engine/core/i18n/bitmap_font.h"
#include "engine/core/i18n/catalog.h"
#include "engine/core/i18n/format.h"
#include "engine/core/i18n/localization.h"
#include "engine/ui/sfnt_validate.h"
#include "sdk/runtime/i18n.h"
#include "sdk/runtime/mod_ui.h"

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
namespace
{

core::i18n::OutlineFontData ToCoreOutlines(const OutlineFontSet& set)
{
    return core::i18n::OutlineFontData{
        .regular = set.regular,
        .bold = set.bold,
    };
}

std::vector<core::i18n::FormatArg> ConvertArgs(std::span<const runtime::LocalizationArg> args)
{
    std::vector<core::i18n::FormatArg> out;
    out.reserve(args.size());
    for (const auto& arg : args)
    {
        if (arg.kind == runtime::LocalizationArg::Kind::Int)
        {
            out.push_back(core::i18n::FormatArg::Int(arg.name, arg.int_value));
        }
        else
        {
            out.push_back(core::i18n::FormatArg::String(arg.name, arg.string_value));
        }
    }
    return out;
}

} // namespace

struct LocalizationLayers::Impl
{
    core::i18n::LocalizationService service;
    OutlineFontSet mod_outline_fonts;
    OutlineFontSet language_outline_fonts;
};

struct Localization::Impl
{
    core::i18n::LocalCatalogState local;
};

LocalizationLayers::LocalizationLayers() noexcept = default;
LocalizationLayers::~LocalizationLayers() = default;

LocalizationLayers::Impl& LocalizationLayers::EnsureImpl()
{
    if (!m_impl)
    {
        m_impl = std::make_unique<Impl>();
    }
    return *m_impl;
}

core::i18n::LocalizationService& LocalizationLayers::Service()
{
    return EnsureImpl().service;
}

const core::i18n::LocalizationService* LocalizationLayers::ServiceOrNull() const noexcept
{
    return m_impl ? &m_impl->service : nullptr;
}

void LocalizationLayers::BumpRevision() noexcept
{
    EnsureImpl().service.BumpContentRevision();
}

void LocalizationLayers::BumpContentRevision() noexcept
{
    EnsureImpl().service.BumpContentRevision();
}

void LocalizationLayers::BumpFontRevision() noexcept
{
    EnsureImpl().service.BumpFontRevision();
}

const BitmapFont& LocalizationLayers::ModFont() const noexcept
{
    static const BitmapFont kEmptyFont{};
    return m_impl ? m_impl->service.ModFont() : kEmptyFont;
}

const BitmapFont& LocalizationLayers::LanguageFont() const noexcept
{
    static const BitmapFont kEmptyFont{};
    return m_impl ? m_impl->service.LanguageFont() : kEmptyFont;
}

const OutlineFontSet& LocalizationLayers::ModOutlineFonts() const noexcept
{
    static const OutlineFontSet kEmptyOutlines{};
    return m_impl ? m_impl->mod_outline_fonts : kEmptyOutlines;
}

const OutlineFontSet& LocalizationLayers::LanguageOutlineFonts() const noexcept
{
    static const OutlineFontSet kEmptyOutlines{};
    return m_impl ? m_impl->language_outline_fonts : kEmptyOutlines;
}

std::uint64_t LocalizationLayers::ContentRevision() const noexcept
{
    return m_impl ? m_impl->service.ContentRevision() : 0U;
}

std::uint64_t LocalizationLayers::GlyphFontRevision() const noexcept
{
    return m_impl ? m_impl->service.FontRevision() : 0U;
}

std::uint64_t LocalizationLayers::FontRevision() const noexcept
{
    return m_impl ? m_impl->service.CombinedRevision() : 0U;
}

void LocalizationLayers::SetScriptCatalog(Catalog catalog)
{
    EnsureImpl().service.SetScriptCatalog(std::move(catalog));
}

bool LocalizationLayers::ApplyModCatalog(std::string_view data, std::string_view font,
                                         std::span<const std::string> extra_tables,
                                         OutlineFontSet outline_fonts)
{
    Impl& impl = EnsureImpl();
    if (!impl.service.ApplyModCatalog(data, font, extra_tables, ToCoreOutlines(outline_fonts)))
    {
        return false;
    }
    impl.mod_outline_fonts = std::move(outline_fonts);
    return true;
}

void LocalizationLayers::SetModOutlineFonts(OutlineFontSet outline_fonts)
{
    Impl& impl = EnsureImpl();
    impl.service.SetModOutlineFonts(ToCoreOutlines(outline_fonts));
    impl.mod_outline_fonts = std::move(outline_fonts);
}

bool LocalizationLayers::ApplyLanguage(std::string_view data, std::string_view font,
                                       const std::filesystem::path& directory,
                                       std::span<const std::string> extra_tables,
                                       OutlineFontSet outline_fonts)
{
    Impl& impl = EnsureImpl();
    if (!impl.service.ApplyLanguage(data, font, directory, extra_tables,
                                    ToCoreOutlines(outline_fonts)))
    {
        return false;
    }
    impl.language_outline_fonts = std::move(outline_fonts);
    return true;
}

bool LocalizationLayers::PollLanguageTablesReload()
{
    return m_impl && m_impl->service.PollLanguageTablesReload();
}

std::string_view LocalizationLayers::Text(std::string_view id, std::string_view fallback) const
{
    return m_impl ? m_impl->service.Text(id, fallback) : fallback;
}

core::i18n::FormatResult LocalizationLayers::Format(std::string_view id,
                                                    std::span<const core::i18n::FormatArg> args,
                                                    std::string_view fallback) const
{
    if (!m_impl)
    {
        return core::i18n::FormatMessage(fallback, core::i18n::LocaleId{}, args);
    }
    return m_impl->service.Format(id, args, fallback);
}

bool LocalizationLayers::ContainsPrefix(std::string_view prefix) const
{
    return m_impl && m_impl->service.ContainsPrefix(prefix);
}

bool LocalizationLayers::HasTranslations() const noexcept
{
    return m_impl && m_impl->service.HasTranslations();
}

Localization::Localization() : m_layers(std::make_shared<LocalizationLayers>()) {}

Localization::Localization(std::shared_ptr<LocalizationLayers> layers)
    : m_layers(layers ? std::move(layers) : std::make_shared<LocalizationLayers>())
{
}

Localization::~Localization() = default;

Localization::Localization(Localization&&) noexcept = default;
Localization& Localization::operator=(Localization&&) noexcept = default;

LocalizationLayers& Localization::EnsureLayers()
{
    if (!m_layers)
    {
        m_layers = std::make_shared<LocalizationLayers>();
    }
    return *m_layers;
}

Localization::Impl& Localization::EnsureLocal()
{
    if (!m_local)
    {
        m_local = std::make_unique<Impl>();
    }
    return *m_local;
}

std::shared_ptr<LocalizationLayers> Localization::Layers() const noexcept
{
    return m_layers;
}

void Localization::BindLayers(std::shared_ptr<LocalizationLayers> layers)
{
    m_layers = layers ? std::move(layers) : std::make_shared<LocalizationLayers>();
}

void Localization::SetScriptCatalog(Catalog catalog)
{
    EnsureLayers().SetScriptCatalog(std::move(catalog));
}

bool Localization::ApplyModCatalog(std::string_view data, std::string_view font,
                                   std::span<const std::string> extra_tables,
                                   OutlineFontSet outline_fonts)
{
    return EnsureLayers().ApplyModCatalog(data, font, extra_tables, std::move(outline_fonts));
}

void Localization::SetModOutlineFonts(OutlineFontSet outline_fonts)
{
    EnsureLayers().SetModOutlineFonts(std::move(outline_fonts));
}

bool Localization::ApplyLanguage(std::string_view data, std::string_view font,
                                 const std::filesystem::path& directory,
                                 std::span<const std::string> extra_tables,
                                 OutlineFontSet outline_fonts)
{
    return EnsureLayers().ApplyLanguage(data, font, directory, extra_tables,
                                        std::move(outline_fonts));
}

bool Localization::PollLanguageTablesReload()
{
    return m_layers && m_layers->PollLanguageTablesReload();
}

const BitmapFont& Localization::ModFont() const noexcept
{
    static const BitmapFont kEmptyFont{};
    return m_layers ? m_layers->ModFont() : kEmptyFont;
}

const BitmapFont& Localization::LanguageFont() const noexcept
{
    static const BitmapFont kEmptyFont{};
    return m_layers ? m_layers->LanguageFont() : kEmptyFont;
}

bool Localization::SetLocale(std::string_view tag)
{
    const auto parsed = core::i18n::LocaleId::Parse(tag);
    if (!parsed)
    {
        return false;
    }
    const bool changed = EnsureLayers().Service().SetActiveLocale(*parsed);
    if (changed)
    {
        EnsureLayers().BumpContentRevision();
    }
    return true;
}

std::string_view Localization::ActiveLocale() const noexcept
{
    if (m_layers && m_layers->m_impl)
    {
        return m_layers->m_impl->service.ActiveLocaleTag();
    }
    return {};
}

std::uint64_t Localization::ContentRevision() const noexcept
{
    return m_layers ? m_layers->ContentRevision() : 0U;
}

std::uint64_t Localization::GlyphFontRevision() const noexcept
{
    return m_layers ? m_layers->GlyphFontRevision() : 0U;
}

std::uint64_t Localization::FontRevision() const noexcept
{
    return m_layers ? m_layers->FontRevision() : 0U;
}

const BitmapFont& Localization::Font() const noexcept
{
    static const BitmapFont kEmptyFont{};
    return m_local ? m_local->local.font : kEmptyFont;
}

bool Localization::LoadCatalog(std::string_view data)
{
    if (!EnsureLocal().local.LoadCatalog(data))
    {
        return false;
    }
    EnsureLayers().BumpContentRevision();
    return true;
}

void Localization::LoadFromDirectory(const std::filesystem::path& directory)
{
    bool content_changed = false;
    bool font_changed = false;
    EnsureLocal().local.LoadFromDirectory(directory, content_changed, font_changed);
    if (content_changed || (!content_changed && !font_changed))
    {
        EnsureLayers().BumpContentRevision();
    }
    if (font_changed)
    {
        EnsureLayers().BumpFontRevision();
    }
}

bool Localization::PollDirectoryReload()
{
    if (!m_local)
    {
        return false;
    }
    bool content_changed = false;
    bool font_changed = false;
    if (!m_local->local.PollDirectoryReload(content_changed, font_changed))
    {
        return false;
    }
    if (content_changed || (!content_changed && !font_changed))
    {
        EnsureLayers().BumpContentRevision();
    }
    if (font_changed)
    {
        EnsureLayers().BumpFontRevision();
    }
    return true;
}

bool Localization::ValidEntry(std::string_view id, std::string_view value)
{
    return core::i18n::ValidEntry(id, value);
}

bool Localization::ValidateModCatalog(std::string_view data, std::string_view font,
                                      std::span<const std::string> extra_tables)
{
    return core::i18n::LocalizationService::ValidateModCatalog(data, font, extra_tables);
}

std::string_view Localization::Text(std::string_view id, std::string_view fallback) const
{
    if (m_layers && m_layers->m_impl)
    {
        if (m_local)
        {
            return m_layers->m_impl->service.TextWithLocal(id, m_local->local.strings, fallback);
        }
        return m_layers->m_impl->service.Text(id, fallback);
    }
    if (m_local)
    {
        if (const auto hit = m_local->local.strings.TryFind(id); hit.has_value())
        {
            return *hit;
        }
    }
    return fallback;
}

std::string Localization::Format(std::string_view id,
                                 std::span<const runtime::LocalizationArg> args,
                                 std::string_view fallback) const
{
    const auto core_args = ConvertArgs(args);
    if (m_layers && m_layers->m_impl)
    {
        auto res = m_local ? m_layers->m_impl->service.FormatWithLocal(id, m_local->local.strings,
                                                                       core_args, fallback)
                           : m_layers->m_impl->service.Format(id, core_args, fallback);
        return res.ok ? std::move(res.text) : std::string(fallback);
    }
    const std::string_view pattern = Text(id, fallback);
    auto res = core::i18n::FormatMessage(pattern, core::i18n::LocaleId{}, core_args);
    return res.ok ? std::move(res.text) : std::string(fallback);
}

bool Localization::ContainsPrefix(std::string_view prefix) const
{
    if (m_local && m_local->local.strings.ContainsPrefix(prefix))
    {
        return true;
    }
    return m_layers && m_layers->ContainsPrefix(prefix);
}

bool Localization::HasTranslations() const noexcept
{
    return (m_local && !m_local->local.strings.Empty()) ||
           (m_layers && m_layers->HasTranslations());
}

namespace
{

std::span<const std::uint8_t> ResolveOutlineFont(const LocalizationLayers* layers,
                                                 const core::i18n::OutlineFontData* local_fonts,
                                                 bool bold) noexcept
{
    if (layers != nullptr)
    {
        const auto& mod_fonts =
            bold ? layers->ModOutlineFonts().bold : layers->ModOutlineFonts().regular;
        if (!mod_fonts.empty())
        {
            return mod_fonts;
        }
    }
    if (local_fonts != nullptr)
    {
        const auto& local_vec = bold ? local_fonts->bold : local_fonts->regular;
        if (!local_vec.empty())
        {
            return local_vec;
        }
    }
    if (layers != nullptr)
    {
        const auto& lang_fonts =
            bold ? layers->LanguageOutlineFonts().bold : layers->LanguageOutlineFonts().regular;
        return lang_fonts;
    }
    return {};
}

} // namespace

std::span<const std::uint8_t> Localization::ResolveOutlineFontRegular() const noexcept
{
    return ResolveOutlineFont(m_layers.get(), m_local ? &m_local->local.outline_fonts : nullptr,
                              false);
}

std::span<const std::uint8_t> Localization::ResolveOutlineFontBold() const noexcept
{
    return ResolveOutlineFont(m_layers.get(), m_local ? &m_local->local.outline_fonts : nullptr,
                              true);
}

namespace
{
const bool kRegisterModLocalizationOps = []() noexcept
{
    auto& ops = runtime::ActiveModUiOps();
    ops.validate_outline = &ValidateSfntFont;
    ops.validate_mod_catalog = &Localization::ValidateModCatalog;
    ops.valid_localization_entry = &Localization::ValidEntry;
    return true;
}();
} // namespace

} // namespace ui
