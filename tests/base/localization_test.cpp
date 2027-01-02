#include "../test_util.h"
#include "engine/core/i18n/bitmap_font.h"
#include "engine/core/i18n/catalog.h"
#include "engine/core/i18n/format.h"
#include "engine/core/i18n/locale_id.h"
#include "engine/core/i18n/localization.h"
#include "engine/core/i18n/nfc.h"
#include "engine/core/i18n/plural.h"
#include "engine/core/math/endian.h"
#include "engine/core/text/utf8.h"
#include "engine/platform/api/handles.h"
#include "engine/platform/window/host.h"
#include "engine/ui/sfnt_validate.h"
#include "engine/ui/toolkit/backend.h"
#include "engine/ui/toolkit/canvas.h"
#include "engine/ui/toolkit/draw_backend.h"
#include "engine/ui/toolkit/font_atlas.h"
#include "engine/ui/toolkit/game_font.h"
#include "engine/ui/toolkit/localization.h"
#include "engine/ui/toolkit/theme.h"
#include "engine/ui/toolkit/widgets.h"
#include "sdk/runtime/i18n.h"
#include "sdk/runtime/ui_skin.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <doctest.h>
#include <filesystem>
#include <fstream>
#include <ios>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

namespace
{
using namespace ui;

constexpr std::string_view kCatalog = "version = 1\n[strings]\n"
                                      "\"tab.game.label\" = \"遊戲\"\n"
                                      "\"title.settings\" = \"設定\"\n"
                                      "\"sample.replacement\" = \"\xEF\xBF\xBD\"\n";
constexpr std::string_view kFont =
    "# Synthetic bitmap test data.\r\n"
    "00E9:000000080010387C7C7C380000000000\r\n"
    "904A:0000000000007FFE400247E2442247E2440244027FFE00000000000000000000\n"
    "20000:0000000000007FFE400247E2442247E2440244027FFE00000000000000000000\n";

bool CheckCatalog()
{
    Localization locale;
    return locale.LoadCatalog(kCatalog) && locale.Text("tab.game.label", "Game") == "遊戲" &&
           locale.Text("missing", "Fallback") == "Fallback" &&
           !locale.LoadCatalog("version = 2\n[strings]\n") &&
           !locale.LoadCatalog("version = 1.0\n[strings]\n") &&
           !locale.LoadCatalog("version = 1\n[strings]\nentry = 3\n") &&
           !locale.LoadCatalog("version = 1\n[strings]\nentry = \"\\u0000\"\n") &&
           !locale.LoadCatalog("version = 1\n[strings]\nentry = \"\xC0\xAF\"\n") &&
           !locale.LoadCatalog("version = 1\n[strings]\nentry = \"\xF4\x90\x80\x80\"\n") &&
           locale.Text("title.settings", "Settings") == "設定";
}

bool CheckLargeAndNestedCatalogs()
{
    Localization locale;
    constexpr std::string_view kNested = R"(version = 1
[strings]
"title.settings" = "Configurações"

[game.item]
"1" = "Erva"
"2" = "Poção"

[game.ability]
"10" = "Sopro de Fogo"

[master]
"0" = "Bunyan"

[area]
"1" = "McNeil"
)";
    if (!locale.LoadCatalog(kNested) || locale.Text("title.settings", "") != "Configurações" ||
        locale.Text("game.item.1", "") != "Erva" || locale.Text("game.item.2", "") != "Poção" ||
        locale.Text("game.ability.10", "") != "Sopro de Fogo" ||
        locale.Text("master.0", "") != "Bunyan" || locale.Text("area.1", "") != "McNeil")
    {
        return false;
    }
    if (locale.LoadCatalog("version = 1\n[strings]\n\"game.item.1\" = \"A\"\n"
                           "[game.item]\n\"1\" = \"B\"\n"))
    {
        return false;
    }
    std::string big = "version = 1\n[strings]\n";
    for (int i = 0; i < 6000; ++i)
    {
        big += "\"game.dialogue.big." + std::to_string(i) + "\" = \"Translated line number " +
               std::to_string(i) + " with extended content.\"\n";
    }
    return big.size() > (256UZ * 1024UZ) && locale.LoadCatalog(big) &&
           locale.Text("game.dialogue.big.5999", "").starts_with("Translated line number 5999");
}

bool CheckHotReloadAndSubfolder()
{
    namespace fs = std::filesystem;
    const test_util::ScopedTempDir temp_dir("l10n-reload");
    const fs::path& root = temp_dir.path();
    const bool setup_ok =
        test_util::WriteText(root / "localization.toml",
                             "version = 1\n[strings]\n\"title.settings\" = \"First\"\n") &&
        test_util::WriteText(root / "localization/items.toml",
                             "version = 1\n[game.item]\n\"1\" = \"Herb\"\n");
    if (!setup_ok)
    {
        return false;
    }
    Localization locale;
    locale.LoadFromDirectory(root);
    const fs::path items_path = root / "localization/items.toml";
    std::error_code ec;
    auto mtime = fs::last_write_time(items_path, ec);
    const auto rev0 = locale.FontRevision();
    const bool initial_ok = locale.Text("title.settings", "") == "First" &&
                            locale.Text("game.item.1", "") == "Herb" &&
                            !locale.PollDirectoryReload();

    const bool write_ok =
        test_util::WriteText(items_path, "version = 1\n[game.item]\n\"1\" = \"Erva\"\n");
    mtime += std::chrono::seconds(2);
    fs::last_write_time(items_path, mtime, ec);
    const bool reloaded = write_ok && locale.PollDirectoryReload() &&
                          locale.FontRevision() != rev0 && locale.Text("game.item.1", "") == "Erva";

    (void)test_util::WriteText(items_path, "version = 999 broken");
    mtime += std::chrono::seconds(2);
    fs::last_write_time(items_path, mtime, ec);
    const bool kept_previous =
        !locale.PollDirectoryReload() && locale.Text("game.item.1", "") == "Erva";

    return initial_ok && reloaded && kept_previous;
}

bool CheckModCatalog()
{
    constexpr std::string_view kModCatalog =
        "version = 1\n[strings]\n\"tab.game.label\" = \"Jogo\"\n";
    constexpr std::string_view kEmptyCatalog = "version = 1\n[strings]\n";
    Localization local;
    Localization defaults(local.Layers());
    if (!local.LoadCatalog(kCatalog) || defaults.HasTranslations() ||
        !Localization::ValidateModCatalog(kModCatalog) ||
        Localization::ValidateModCatalog(kEmptyCatalog) || defaults.HasTranslations() ||
        !local.ApplyModCatalog(kModCatalog))
    {
        return false;
    }

    const bool layered = defaults.HasTranslations() && !local.ApplyModCatalog(kEmptyCatalog) &&
                         local.Text("tab.game.label", "Game") == "Jogo" &&
                         local.Text("title.settings", "Settings") == "設定" &&
                         local.Text("missing", "Fallback") == "Fallback";
    const Localization isolated;
    return local.ApplyModCatalog({}) && layered && !isolated.HasTranslations() &&
           isolated.Text("tab.game.label", "Game") == "Game" && !defaults.HasTranslations() &&
           local.Text("tab.game.label", "Game") == "遊戲";
}

bool CheckPackFont()
{
    Localization local;
    const auto before = local.FontRevision();
    if (!local.ApplyModCatalog(kCatalog, kFont))
    {
        return false;
    }
    const auto loaded = local.FontRevision();
    const bool preserved = !local.ApplyModCatalog(kCatalog, "broken") &&
                           local.FontRevision() == loaded && local.ModFont().Find(U'遊') != nullptr;
    return local.ApplyModCatalog({}) && preserved && loaded != before &&
           local.FontRevision() != loaded && local.ModFont().Find(U'遊') == nullptr;
}

bool CheckDecoder()
{
    constexpr std::string_view kText = "\xC0\xAF"
                                       "A𠀀";
    std::size_t pos = 0U;
    std::string_view tail = "A𠀀";
    core::string::RemoveLastUTF8Codepoint(tail);
    return tail == "A" &&
           core::string::NextUTF8Codepoint(kText, pos) == core::string::kReplacementCodepoint &&
           core::string::NextUTF8Codepoint(kText, pos) == core::string::kReplacementCodepoint &&
           core::string::NextUTF8Codepoint(kText, pos) == U'A' &&
           core::string::NextUTF8Codepoint(kText, pos) == U'𠀀' && pos == kText.size();
}

bool CheckGameFontCoverage()
{
    static constexpr std::array<char32_t, 52> kSamples{
        U'A', U'z', U'0', U'9', U'á', U'ã', U'ç', U'é', U'ñ', U'ü', U'ß', U'ª', U'º',
        U'¿', U'¡', U'Ł', U'ł', U'č', U'ž', U'ș', U'ț', U'ğ', U'Ľ', U'ľ', U'Ơ', U'ơ',
        U'Ư', U'ư', U'Ạ', U'ả', U'Д', U'Ж', U'ж', U'я', U'Ё', U'Є', U'І', U'Ї', U'Ґ',
        U'ґ', U'Ђ', U'ђ', U'Љ', U'Њ', U'Ω', U'π', U'θ', U'ψ', U'«', U'»', U'€', U'♥',
    };
    static constexpr std::array<char32_t, 12> kSymbols{
        U'“', U'”', U'‘', U'’', U'…', U'£', U'¥', U'×', U'÷', U'°', U'★', U'♪',
    };
    for (const char32_t cp : kSamples)
    {
        const auto* glyph = LookupGamePixelGlyph(cp);
        if (glyph == nullptr || glyph->width != kGamePixelGlyphWidth || glyph->advance < 3 ||
            glyph->advance > 8)
        {
            std::fprintf(stderr, "Missing/invalid glyph U+%04X\n", static_cast<unsigned>(cp));
            return false;
        }
    }
    for (const char32_t cp : kSymbols)
    {
        if (LookupGamePixelGlyph(cp) == nullptr)
        {
            std::fprintf(stderr, "Missing symbol glyph U+%04X\n", static_cast<unsigned>(cp));
            return false;
        }
    }
    const auto ivory = GameTextPaletteColor(0);
    const auto red = GameTextPaletteColor(2);
    const auto blue = GameTextPaletteColor(3);
    const auto shadow = GameTextShadowColor();
    return ivory.r > 0.9F && red.r > red.b && blue.b > blue.r && shadow.a > 0.8F;
}

bool CheckThirteenLocaleCorpusCoverage()
{
    static constexpr std::array<std::string_view, 13> kLocaleSamples{{
        "Settings: Save & Load «OK» … 100% ♥ ★ ♪",
        "Definições: Poção, Coração, Ação, 1ª/2ª opção «sim»",
        "Configurações: Atenção, Vídeo, Função, 1º lugar",
        "Ajustes: ¡Cuidado! ¿Seguro? Niño, Español, acción",
        "Paramètres : Épée, Château, Français, « oui », €",
        "Einstellungen: Größe, Straße,Grüße, Öffnen, Zurück",
        "Impostazioni: Più, Già, Così, Perché, È pronto",
        "Ustawienia: Łódź, Żółć, Źdźbło, Gęś, Ćwiczenie",
        "Настройки: Дыхание Огня III, Дракон, Ёлка, «да»",
        "設定：やくそう、セーブ、ロード。",
        "설정: 아이템, 저장, 불러오기",
        "设置：药草，存档，读档。",
        "設定：藥草，存檔，讀檔。",
    }};
    for (std::size_t idx = 0U; idx < kLocaleSamples.size(); ++idx)
    {
        const std::string_view sample = kLocaleSamples[idx];
        const bool expect_pixel = idx < 9U;
        std::size_t pos = 0U;
        while (pos < sample.size())
        {
            const char32_t cp = core::string::NextUTF8Codepoint(sample, pos);
            if (cp == core::string::kReplacementCodepoint)
            {
                return false;
            }
            if (expect_pixel && !HasGamePixelGlyph(cp))
            {
                std::fprintf(stderr, "Locale sample %zu missing pixel glyph U+%04X\n", idx,
                             static_cast<unsigned>(cp));
                return false;
            }
        }
    }
    return true;
}

bool CheckFont()
{
    BitmapFont font;
    if (!font.LoadHex(kFont) || font.Find(U'é') == nullptr || font.Find(U'遊') == nullptr ||
        font.Find(U'𠀀') == nullptr || font.Find(U'A') != nullptr ||
        font.LoadHex("D800:00000000000000000000000000000000") ||
        font.LoadHex("00E9:0000000000000000000000000000000G") ||
        font.LoadHex("00E9:00000000000000000000000000000000\n"
                     "00E9:00000000000000000000000000000000") ||
        font.Find(U'é') == nullptr)
    {
        return false;
    }
    Localization locale;
    if (!locale.ApplyModCatalog(kCatalog, kFont))
    {
        return false;
    }
    Backend backend(&locale);
    if (!backend.InitHeadless())
    {
        return false;
    }
    backend.BeginFrame({640.0F, 480.0F});
    const Canvas canvas(&backend, MakeFrame({640.0F, 480.0F}, 1.0F, {}));
    ui::UITheme theme;
    constexpr std::array<std::uint8_t, 4U> kWhitePixel{255U, 255U, 255U, 255U};
    theme.skin_tex = backend.CreateTextureRgba8(1, 1, kWhitePixel);
    theme.game_skin = true;
    theme.game_style = true;
    theme.ui_font = ui::UIFontMode::Game;
    constexpr auto kLetterIndex = static_cast<std::size_t>('A') - runtime::kSkinAsciiStart;
    theme.font_ascii[kLetterIndex] = {
        .uv = {.u0 = 0.0F, .v0 = 0.0F, .u1 = 1.0F, .v1 = 1.0F, .width = 1, .height = 1},
        .advance = 6U};
    constexpr float kSize = 12.0F;
    constexpr std::string_view kText = "Aé遊𠀀";
    const auto size = MeasureUIText(canvas, kText, kSize, theme);
    const bool fitted = FitUIText(canvas, kText, kSize, size.x - kSize, theme).starts_with("Aé");
    DrawUIText(canvas, {0.0F, 0.0F}, kSize, {1.0F, 1.0F, 1.0F, 1.0F}, 1.0F, kText, theme);
    backend.EndFrame();
    const auto rendered = backend.CaptureDrawData();
    constexpr float kWidth = 36.0F;
    return fitted && std::abs(size.x - kWidth) < 0.01F && std::abs(size.y - kSize) < 0.01F &&
           rendered.cmds.size() >= 2U && rendered.vertices.size() >= 16U;
}

bool CheckGameFallbackMetrics()
{
    Localization locale;
    if (!locale.ApplyModCatalog(kCatalog, kFont))
    {
        return false;
    }
    Backend backend(&locale);
    if (!backend.InitHeadless())
    {
        return false;
    }
    backend.BeginFrame({640.0F, 480.0F});

    constexpr float kCell = 12.0F;
    constexpr float kTolerance = 0.01F;
    const auto game = backend.MeasureGameTextFallback("ã", kCell, false);
    const auto bitmap = backend.MeasureGameTextFallback("é", kCell, false);
    const auto normal_bitmap = backend.MeasureText("é", kCell, false);
    const bool advances_match =
        game.x >= 5.0F && game.x <= 8.0F && std::abs(bitmap.x - normal_bitmap.x) < kTolerance;

    backend.AddGameTextFallback({{}, kCell, kWhite, "ãé", false});
    backend.EndFrame();
    const auto rendered = backend.CaptureDrawData();
    constexpr std::size_t kQuad = 4U;
    if (!advances_match || rendered.vertices.size() != 2U * kQuad)
    {
        return false;
    }
    const auto* game_vertices = rendered.vertices.data();
    const auto* bitmap_vertices = game_vertices + kQuad;
    constexpr std::size_t kBottomRight = 2U;
    const float game_height = game_vertices[kBottomRight].y - game_vertices[0].y;
    return std::abs(game_height - kCell) < kTolerance &&
           std::abs(game_vertices[0].y) < kTolerance &&
           std::abs(bitmap_vertices[0].x - game.x) < kTolerance &&
           std::abs(bitmap_vertices[0].y) < kTolerance &&
           std::abs(bitmap_vertices[kBottomRight].y - kCell) < kTolerance;
}

bool CheckGameHQGlyphRaster()
{
    const auto* glyph_a = LookupGamePixelGlyph(U'A');
    const auto* glyph_x = LookupGamePixelGlyph(U'X');
    const auto* glyph_slash = LookupGamePixelGlyph(U'/');
    if (glyph_a == nullptr || glyph_x == nullptr || glyph_slash == nullptr)
    {
        return false;
    }
    const UpscaledGlyphMask hq_a = UpscaleGameGlyph2x(*glyph_a);
    const UpscaledGlyphMask hq_x = UpscaleGameGlyph2x(*glyph_x);
    const UpscaledGlyphMask hq_slash = UpscaleGameGlyph2x(*glyph_slash);
    if (hq_a.width != glyph_a->width * kGameHQScale ||
        hq_a.height != kGamePixelGlyphHeight * kGameHQScale ||
        hq_a.bearing_x != glyph_a->bearing_x * kGameHQScale ||
        hq_a.advance != glyph_a->advance * kGameHQScale ||
        hq_x.width != glyph_x->width * kGameHQScale || hq_slash.height != 24)
    {
        return false;
    }
    // Crisp straight edge preservation: solid 3x3 block keeps interior and straight edges intact;
    // Scale2x/EPX chamfers only the four outer 1px corners.
    GamePixelGlyph block{};
    block.width = 5;
    block.advance = 5;
    block.rows[2] = 0b01110000U;
    block.rows[3] = 0b01110000U;
    block.rows[4] = 0b01110000U;
    const UpscaledGlyphMask hq_block = UpscaleGameGlyph2x(block);
    for (int y = 0; y < kGamePixelGlyphHeight * kGameHQScale; ++y)
    {
        for (int x = 0; x < block.width * kGameHQScale; ++x)
        {
            const bool inside = x >= 2 && x < 8 && y >= 4 && y < 10;
            const bool corner = (x == 2 || x == 7) && (y == 4 || y == 9);
            if (hq_block.Pixel(x, y) != (inside && !corner))
            {
                return false;
            }
        }
    }
    // Diagonal smoothing: a 2-pixel staircase should round the inner corner via EPX.
    GamePixelGlyph diag{};
    diag.width = 4;
    diag.advance = 4;
    diag.rows[1] = 0b01000000U;
    diag.rows[2] = 0b00100000U;
    const UpscaledGlyphMask hq_diag = UpscaleGameGlyph2x(diag);
    return hq_diag.Pixel(4, 3) && hq_diag.Pixel(3, 4);
}

bool CheckGameHQUpscalingAndCache()
{
    if (!CheckGameHQGlyphRaster())
    {
        return false;
    }
    // Backend cache stability and invalidation across HQ toggle and FontRevision bump.
    Localization locale;
    Backend backend(&locale);
    if (!backend.InitHeadless())
    {
        return false;
    }
    constexpr std::string_view kSample = "BOF3 HQ / X!";
    backend.BeginFrame({640.0F, 480.0F});
    const Vec2 m_pixel = backend.MeasureGameTextFallback(kSample, 24.0F, false);
    const std::uint32_t gen_pixel = backend.PixelAtlasGeneration();
    const Vec2 m_pixel_cached = backend.MeasureGameTextFallback(kSample, 24.0F, false);
    if (backend.PixelAtlasGeneration() != gen_pixel ||
        std::fabs(m_pixel.x - m_pixel_cached.x) > 0.01F)
    {
        backend.Shutdown();
        return false;
    }
    backend.SetPixelFontHQ(true);
    const Vec2 m_hq = backend.MeasureGameTextFallback(kSample, 24.0F, false);
    const std::uint32_t gen_hq = backend.PixelAtlasGeneration();
    const Vec2 m_hq_cached = backend.MeasureGameTextFallback(kSample, 24.0F, false);
    if (!backend.PixelFontHQ() || gen_hq == 0U || backend.PixelAtlasGeneration() != gen_hq ||
        std::fabs(m_hq.x - m_pixel.x) > 0.01F || std::fabs(m_hq.y - m_pixel.y) > 0.01F ||
        std::fabs(m_hq_cached.x - m_hq.x) > 0.01F)
    {
        backend.Shutdown();
        return false;
    }
    // Switching back to 1x keeps the cached 1x atlas intact without resetting it.
    backend.SetPixelFontHQ(false);
    if (backend.PixelFontHQ() || backend.PixelAtlasGeneration() != gen_pixel)
    {
        backend.Shutdown();
        return false;
    }
    // Bump FontRevision and ensure next frame invalidates both pixel atlases cleanly.
    (void)locale.ApplyModCatalog("version = 1\n[strings]\n\"ui.hq\" = \"OK\"\n");
    backend.BeginFrame({640.0F, 480.0F});
    const std::uint32_t gen_pixel_after = backend.PixelAtlasGeneration();
    backend.SetPixelFontHQ(true);
    const std::uint32_t gen_hq_after = backend.PixelAtlasGeneration();
    backend.Shutdown();
    return gen_pixel_after > gen_pixel && gen_hq_after > gen_hq;
}

bool WriteFontBytes(const std::filesystem::path& p, const std::vector<std::uint8_t>& data)
{
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(data.data()),
              static_cast<std::streamsize>(data.size()));
    return out.good();
}

bool CheckCustomTtfReloadCycle(const std::filesystem::path& temp_path,
                               const std::filesystem::path& fonts_dir,
                               const std::vector<std::uint8_t>& valid_ttf)
{
    // 2. Valid ui.ttf + ui_bold.ttf hot-reload via FontRevision() and activate.
    Localization locale;
    locale.LoadFromDirectory(temp_path);
    FontAtlas fallback_atlas(&locale);
    if (!fallback_atlas.Init() || !fallback_atlas.Ready() ||
        fallback_atlas.UsingCustomRegularFont() || fallback_atlas.UsingCustomBoldFont())
    {
        return false;
    }
    const std::uint64_t rev_before = locale.FontRevision();
    std::this_thread::sleep_for(std::chrono::milliseconds(15));
    if (!WriteFontBytes(fonts_dir / "ui.ttf", valid_ttf) ||
        !WriteFontBytes(fonts_dir / "ui_bold.ttf", valid_ttf))
    {
        return false;
    }
    if (!locale.PollDirectoryReload() || locale.FontRevision() <= rev_before)
    {
        return false;
    }
    FontAtlas custom_atlas(&locale);
    if (!custom_atlas.Init() || !custom_atlas.UsingCustomRegularFont() ||
        !custom_atlas.UsingCustomBoldFont() ||
        custom_atlas.MeasureText("Settings", 18.0F, false, FontLayout::Default).x <= 0.0F)
    {
        return false;
    }
    // Removing custom fonts restores both embedded weights.
    const std::uint64_t rev_custom = locale.FontRevision();
    std::error_code ec;
    std::filesystem::remove(fonts_dir / "ui.ttf", ec);
    std::filesystem::remove(fonts_dir / "ui_bold.ttf", ec);
    if (!locale.PollDirectoryReload() || locale.FontRevision() <= rev_custom)
    {
        return false;
    }
    custom_atlas.Reset();
    return custom_atlas.Init() && !custom_atlas.UsingCustomRegularFont() &&
           !custom_atlas.UsingCustomBoldFont();
}

bool CheckCustomModernTtfOverride()
{
    namespace fs = std::filesystem;
    const std::array<std::uint8_t, 8> garbage = {0xDEU, 0xADU, 0xBEU, 0xEFU, 1U, 2U, 3U, 4U};
    if (FontAtlas::ValidateOutlineFont({}) || FontAtlas::ValidateOutlineFont(garbage))
    {
        return false;
    }
    FontAtlas builtin;
    if (!builtin.Init() || builtin.UsingCustomRegularFont() || builtin.UsingCustomBoldFont())
    {
        return false;
    }
    for (const float size : {12.0F, 18.0F, 24.0F, 48.0F, 96.0F})
    {
        const auto width = [&](std::string_view text, bool bold)
        { return builtin.MeasureText(text, size, bold, FontLayout::Default).x; };
        if (width("Settings", true) <= width("Settings", false))
        {
            return false;
        }
        for (const bool bold : {false, true})
        {
            const float missing = width("\uFFFD", bold);
            for (const auto cp : {U'\uE000', U'É', U'ç', U'ñ', U'Č'})
            {
                const auto* glyph = builtin.GetGlyph(cp, size, bold, FontLayout::Default);
                if (glyph == nullptr || !glyph->visible || glyph->advance_x == missing)
                {
                    return false;
                }
            }
        }
    }
    const std::span<const std::uint8_t> valid_span = builtin.RegularTtfBytes();
    const std::vector<std::uint8_t> valid_ttf(valid_span.begin(), valid_span.end());
    if (!FontAtlas::ValidateOutlineFont(valid_ttf))
    {
        return false;
    }
    const test_util::ScopedTempDir temp("bof3-custom-ttf");
    const fs::path fonts_dir = temp.path() / "localization/fonts";
    std::error_code ec;
    fs::create_directories(fonts_dir, ec);
    if (ec || !WriteFontBytes(fonts_dir / "ui.ttf", {garbage.begin(), garbage.end()}))
    {
        return false;
    }
    return CheckCustomTtfReloadCycle(temp.path(), fonts_dir, valid_ttf);
}

bool CheckCoreI18nLocaleAndPrecedence()
{
    using core::i18n::LocaleId;
    using core::i18n::LocalizationService;

    const auto pt_br = LocaleId::Parse("pt_br");
    const auto zh_hk = LocaleId::Parse("zh-hk");
    const auto zh_mo = LocaleId::Parse("zh_MO");
    const auto zh_hant_hk = LocaleId::Parse("zh-HANT-hk");
    if (!pt_br || pt_br->Canonical() != "pt-BR" || !zh_hk || zh_hk->Canonical() != "zh-HK" ||
        !zh_mo || zh_mo->Canonical() != "zh-MO" || !zh_hant_hk ||
        zh_hant_hk->Canonical() != "zh-Hant-HK")
    {
        return false;
    }
    if (LocaleId::Parse("").has_value() || LocaleId::Parse("123").has_value() ||
        LocaleId::Parse("en-US-extra-bad").has_value() || LocaleId::Parse("pt--BR").has_value())
    {
        return false;
    }

    const auto pt_chain = pt_br->ParentChain();
    if (pt_chain.size() != 2U || pt_chain[0].Canonical() != "pt-BR" ||
        pt_chain[1].Canonical() != "pt")
    {
        return false;
    }
    const auto hk_chain = zh_hk->ParentChain();
    if (hk_chain.size() != 3U || hk_chain[0].Canonical() != "zh-HK" ||
        hk_chain[1].Canonical() != "zh-TW" || hk_chain[2].Canonical() != "zh")
    {
        return false;
    }
    const auto mo_chain = zh_mo->ParentChain();
    if (mo_chain.size() != 3U || mo_chain[1].Canonical() != "zh-TW" ||
        !zh_hk->Matches(*LocaleId::Parse("zh-TW")) || !pt_br->Matches(*LocaleId::Parse("pt")))
    {
        return false;
    }

    const std::array<LocaleId, 3> available{
        *LocaleId::Parse("en-US"),
        *LocaleId::Parse("zh-TW"),
        *LocaleId::Parse("pt"),
    };
    if (zh_hk->BestMatchIndex(available) != 1U || pt_br->BestMatchIndex(available) != 2U)
    {
        return false;
    }

    LocalizationService service;
    const bool registered =
        service.SetFallbackCatalog("version = 1\n[strings]\n"
                                   "\"k.script\" = \"fb-script\"\n"
                                   "\"k.mod\" = \"fb-mod\"\n"
                                   "\"k.local\" = \"fb-local\"\n"
                                   "\"k.regional\" = \"fb-regional\"\n"
                                   "\"k.parent\" = \"fb-parent\"\n"
                                   "\"k.fallback\" = \"fb-only\"\n") &&
        service.RegisterLocaleCatalog(*LocaleId::Parse("pt"), "version = 1\n[strings]\n"
                                                              "\"k.regional\" = \"pt-parent\"\n"
                                                              "\"k.parent\" = \"pt-only\"\n") &&
        service.RegisterLocaleCatalog(*pt_br, "version = 1\n[strings]\n"
                                              "\"k.regional\" = \"pt-br-exact\"\n") &&
        service.SetActiveLocale(*pt_br) &&
        service.SetLocalCatalog("version = 1\n[strings]\n"
                                "\"k.local\" = \"local-win\"\n"
                                "\"k.mod\" = \"local-lose\"\n") &&
        service.ApplyModCatalog("version = 1\n[strings]\n"
                                "\"k.mod\" = \"mod-win\"\n"
                                "\"k.script\" = \"mod-lose\"\n");
    if (!registered)
    {
        return false;
    }
    service.SetScriptCatalog({{"k.script", "script-win"}});

    const bool precedence_ok = service.Text("k.script", "call") == "script-win" &&
                               service.Text("k.mod", "call") == "mod-win" &&
                               service.Text("k.local", "call") == "local-win" &&
                               service.Text("k.regional", "call") == "pt-br-exact" &&
                               service.Text("k.parent", "call") == "pt-only" &&
                               service.Text("k.fallback", "call") == "fb-only" &&
                               service.Text("k.missing", "call") == "call";

    const bool hk_fallback_ok =
        service.RegisterLocaleCatalog(*LocaleId::Parse("zh-TW"),
                                      "version = 1\n[strings]\n\"k.hk\" = \"繁體\"\n") &&
        service.SetActiveLocale(*zh_hk) && service.Text("k.hk", "miss") == "繁體";

    return precedence_ok && hk_fallback_ok;
}

bool CheckCoreI18nFormatAndPlurals()
{
    using core::i18n::FormatArg;
    using core::i18n::FormatMessage;
    using core::i18n::PluralCategory;
    using core::i18n::SelectPluralCategory;
    using core::i18n::ValidateMessagePattern;

    // CLDR plural rules across en/de/fr/pt/es/it/ru/pl/ja/zh/ko.
    const bool plurals_ok = SelectPluralCategory("en", 0) == PluralCategory::Other &&
                            SelectPluralCategory("en", 1) == PluralCategory::One &&
                            SelectPluralCategory("en", 2) == PluralCategory::Other &&
                            SelectPluralCategory("de", 1) == PluralCategory::One &&
                            SelectPluralCategory("fr", 0) == PluralCategory::One &&
                            SelectPluralCategory("fr", 1) == PluralCategory::One &&
                            SelectPluralCategory("fr", 2) == PluralCategory::Other &&
                            SelectPluralCategory("pt-BR", 0) == PluralCategory::One &&
                            SelectPluralCategory("pt-BR", 2) == PluralCategory::Other &&
                            SelectPluralCategory("es", 1) == PluralCategory::One &&
                            SelectPluralCategory("it", 2) == PluralCategory::Other &&
                            SelectPluralCategory("ru", 1) == PluralCategory::One &&
                            SelectPluralCategory("ru", 2) == PluralCategory::Few &&
                            SelectPluralCategory("ru", 5) == PluralCategory::Many &&
                            SelectPluralCategory("ru", 11) == PluralCategory::Many &&
                            SelectPluralCategory("ru", 21) == PluralCategory::One &&
                            SelectPluralCategory("ru", 24) == PluralCategory::Few &&
                            SelectPluralCategory("pl", 1) == PluralCategory::One &&
                            SelectPluralCategory("pl", 2) == PluralCategory::Few &&
                            SelectPluralCategory("pl", 5) == PluralCategory::Many &&
                            SelectPluralCategory("pl", 22) == PluralCategory::Few &&
                            SelectPluralCategory("pl", 21) == PluralCategory::Many &&
                            SelectPluralCategory("ja", 1) == PluralCategory::Other &&
                            SelectPluralCategory("zh-TW", 1) == PluralCategory::Other &&
                            SelectPluralCategory("ko", 1) == PluralCategory::Other;

    // Single-brace game control tokens survive interpolation and plural selection untouched.
    constexpr std::string_view kPattern =
        "{COLOR:02}${hero}{NOCOLOR} found "
        "${count, plural, zero {no items{WAIT}} one {# item{NL}Cost \\${1\\} \\#1{WAIT}} "
        "other {# items{NL}Cost \\${#\\} \\#2{WAIT}}}{END}";
    const std::array<FormatArg, 2> args_zero{FormatArg::String("hero", "Ryu"),
                                             FormatArg::Int("count", 0)};
    const std::array<FormatArg, 2> args_one{FormatArg::String("hero", "Ryu"),
                                            FormatArg::Int("count", 1)};
    const std::array<FormatArg, 2> args_five{FormatArg::String("hero", "Ryu"),
                                             FormatArg::Int("count", 5)};

    const auto r0 = FormatMessage(kPattern, "en", args_zero);
    const auto r1 = FormatMessage(kPattern, "en", args_one);
    const auto r5 = FormatMessage(kPattern, "en", args_five);
    const auto r_esc = FormatMessage("Literal \\${name} and \\#1{WAIT}", "en", args_one);
    const bool format_ok =
        r0.ok && r0.text == "{COLOR:02}Ryu{NOCOLOR} found no items{WAIT}{END}" && r1.ok &&
        r1.text == "{COLOR:02}Ryu{NOCOLOR} found 1 item{NL}Cost ${1} #1{WAIT}{END}" && r5.ok &&
        r5.text == "{COLOR:02}Ryu{NOCOLOR} found 5 items{NL}Cost ${5} #2{WAIT}{END}" && r_esc.ok &&
        r_esc.text == "Literal ${name} and #1{WAIT}";

    // Russian few/many branch selection.
    constexpr std::string_view kRuPattern =
        "${count, plural, one {# предмет} few {# предмета} many {# предметов} other {#}}";
    const std::array<FormatArg, 1> ru2{FormatArg::Int("count", 2)};
    const std::array<FormatArg, 1> ru5{FormatArg::Int("count", 5)};
    const auto ru_few = FormatMessage(kRuPattern, "ru", ru2);
    const auto ru_many = FormatMessage(kRuPattern, "ru", ru5);

    // Malformed patterns and missing arguments fail cleanly.
    const bool invalid_rejected =
        !ValidateMessagePattern("${unterminated") &&
        !ValidateMessagePattern("${count, plural, one {only one}}") &&
        !FormatMessage("Hello ${missing}", "en", args_one).ok &&
        !FormatMessage("${hero, plural, one {a} other {b}}", "en", args_one).ok;

    // UI adapter IModLocalizationI18n::Format delegates cleanly to core::i18n.
    Localization ui_loc;
    const bool ui_loaded =
        ui_loc.LoadCatalog("version = 1\n[strings]\n\"msg.loot\" = \"${name}: ${n, plural, one {# "
                           "herb{WAIT}} other {# herbs{WAIT}}}{END}\"\n");
    const std::array<runtime::LocalizationArg, 2> ui_args{
        runtime::LocalizationArg::String("name", "Nina"),
        runtime::LocalizationArg::Int("n", 3),
    };
    const std::string ui_formatted = ui_loc.Format("msg.loot", ui_args, "fallback");

    return plurals_ok && format_ok && ru_few.ok && ru_few.text == "2 предмета" && ru_many.ok &&
           ru_many.text == "5 предметов" && invalid_rejected && ui_loaded &&
           ui_formatted == "Nina: 3 herbs{WAIT}{END}";
}

bool CheckCoreI18nRevisionsAndRollback()
{
    using core::i18n::LocalizationService;
    using core::i18n::OutlineFontData;

    LocalizationService service;
    const auto c0 = service.ContentRevision();
    const auto f0 = service.FontRevision();

    // Content-only update bumps content_revision without touching font_revision.
    if (!service.SetLocalCatalog("version = 1\n[strings]\n\"a.key\" = \"First\"\n"))
    {
        return false;
    }
    const auto c1 = service.ContentRevision();
    const auto f1 = service.FontRevision();
    if (c1 != c0 + 1U || f1 != f0)
    {
        return false;
    }

    // Font-only update bumps font_revision without touching content_revision.
    service.SetModOutlineFonts(OutlineFontData{.regular = {1U, 2U, 3U, 4U}, .bold = {}});
    const auto c2 = service.ContentRevision();
    const auto f2 = service.FontRevision();
    if (c2 != c1 || f2 != f1 + 1U)
    {
        return false;
    }

    // Atomic rollback on invalid reload leaves snapshot, strings, fonts, and revisions unchanged.
    const auto snap_before = service.Snapshot();
    const bool bad_catalog = service.SetLocalCatalog("version = 999 broken");
    const bool bad_mod = service.ApplyModCatalog(kCatalog, "not-a-hex-font");
    const bool bad_lang = service.ApplyLanguage("version = 1\n[strings]\nbad = 42\n", {});
    const auto snap_after = service.Snapshot();
    if (bad_catalog || bad_mod || bad_lang || snap_before != snap_after ||
        service.ContentRevision() != c2 || service.FontRevision() != f2 ||
        service.Text("a.key", "") != "First")
    {
        return false;
    }

    // Directory reload rollback preserves prior snapshot and both revisions.
    const test_util::ScopedTempDir temp_dir("core-i18n-rollback");
    const auto toml_path = temp_dir.path() / "localization.toml";
    const auto hex_path = temp_dir.path() / "localization.hex";
    if (!test_util::WriteText(toml_path, "version = 1\n[strings]\n\"dir.k\" = \"Good\"\n") ||
        !test_util::WriteText(hex_path, kFont))
    {
        return false;
    }
    service.LoadLocalFromDirectory(temp_dir.path());
    const auto c3 = service.ContentRevision();
    const auto f3 = service.FontRevision();
    if (service.Text("dir.k", "") != "Good" || service.LocalFont().Find(U'é') == nullptr)
    {
        return false;
    }

    std::error_code ec;
    auto mtime = std::filesystem::last_write_time(hex_path, ec);
    (void)test_util::WriteText(hex_path, "broken-hex-line");
    mtime += std::chrono::seconds(2);
    std::filesystem::last_write_time(hex_path, mtime, ec);
    return !service.PollLocalReload() && service.ContentRevision() == c3 &&
           service.FontRevision() == f3 && service.Text("dir.k", "") == "Good" &&
           service.LocalFont().Find(U'é') != nullptr;
}

bool CheckSfntValidator()
{
    const auto valid_ttf = FontAtlas::EmbeddedModernRegularTtf();
    if (!ui::ValidateSfntFont(valid_ttf))
    {
        return false;
    }

    // 1. Empty / truncated buffers rejected.
    if (ui::ValidateSfntFont({}) || ui::ValidateSfntFont(valid_ttf.first(8U)) ||
        ui::ValidateSfntFont(valid_ttf.first(24U)))
    {
        return false;
    }

    auto write_be16 = [](std::vector<std::uint8_t>& buf, std::size_t off, std::uint16_t v)
    {
        buf[off] = static_cast<std::uint8_t>((v >> 8U) & 0xFFU);
        buf[off + 1U] = static_cast<std::uint8_t>(v & 0xFFU);
    };
    auto write_be32 = [](std::vector<std::uint8_t>& buf, std::size_t off, std::uint32_t v)
    {
        buf[off] = static_cast<std::uint8_t>((v >> 24U) & 0xFFU);
        buf[off + 1U] = static_cast<std::uint8_t>((v >> 16U) & 0xFFU);
        buf[off + 2U] = static_cast<std::uint8_t>((v >> 8U) & 0xFFU);
        buf[off + 3U] = static_cast<std::uint8_t>(v & 0xFFU);
    };
    auto find_table_rec = [](const std::vector<std::uint8_t>& buf,
                             std::string_view tag) -> std::size_t
    {
        if (buf.size() < 12U)
        {
            return 0U;
        }
        const std::uint16_t num_tables = core::endian::ReadBe16(buf.data() + 4U);
        for (std::uint16_t i = 0U; i < num_tables; ++i)
        {
            const std::size_t rec = 12U + (std::size_t{i} * 16U);
            if (rec + 4U <= buf.size() &&
                std::string_view(reinterpret_cast<const char*>(buf.data() + rec), 4U) == tag)
            {
                return rec;
            }
        }
        return 0U;
    };

    // 2. OOB table length and integer-overflow offset+length rejected.
    {
        std::vector<std::uint8_t> oob(valid_ttf.begin(), valid_ttf.end());
        const std::size_t rec = find_table_rec(oob, "head");
        if (rec == 0U)
        {
            return false;
        }
        write_be32(oob, rec + 12U, static_cast<std::uint32_t>(oob.size() + 64U));
        if (ui::ValidateSfntFont(oob))
        {
            return false;
        }
        write_be32(oob, rec + 8U, 0xFFFFFFF0U);
        write_be32(oob, rec + 12U, 0x00000040U);
        if (ui::ValidateSfntFont(oob))
        {
            return false;
        }
    }

    // 3. Corrupt loca (non-monotonic offsets) rejected.
    {
        std::vector<std::uint8_t> bad_loca(valid_ttf.begin(), valid_ttf.end());
        const std::size_t head_rec = find_table_rec(bad_loca, "head");
        const std::size_t loca_rec = find_table_rec(bad_loca, "loca");
        if (head_rec == 0U || loca_rec == 0U)
        {
            return false;
        }
        const std::uint32_t head_off = core::endian::ReadBe32(bad_loca.data() + head_rec + 8U);
        const std::uint32_t loca_off = core::endian::ReadBe32(bad_loca.data() + loca_rec + 8U);
        const std::uint16_t loc_fmt = core::endian::ReadBe16(bad_loca.data() + head_off + 50U);
        if (loc_fmt == 0U)
        {
            write_be16(bad_loca, loca_off, 0xFFFFU);
        }
        else
        {
            write_be32(bad_loca, loca_off, 0x7FFFFFFFU);
        }
        if (ui::ValidateSfntFont(bad_loca))
        {
            return false;
        }
    }

    // 4. Corrupt cmap (OOB subtable offset) rejected.
    {
        std::vector<std::uint8_t> bad_cmap(valid_ttf.begin(), valid_ttf.end());
        const std::size_t cmap_rec = find_table_rec(bad_cmap, "cmap");
        if (cmap_rec == 0U)
        {
            return false;
        }
        const std::uint32_t cmap_off = core::endian::ReadBe32(bad_cmap.data() + cmap_rec + 8U);
        write_be32(bad_cmap, cmap_off + 8U, 0x7FFFFFFFU);
        if (ui::ValidateSfntFont(bad_cmap))
        {
            return false;
        }
    }

    // 5. Corrupt TTC header (numFonts = 0 or > 64) rejected.
    std::array<std::uint8_t, 16> bad_ttc{'t', 't', 'c', 'f', 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    if (ui::ValidateSfntFont(bad_ttc))
    {
        return false;
    }
    bad_ttc[11] = 65U;
    return !ui::ValidateSfntFont(bad_ttc) && !FontAtlas::ValidateOutlineFont(bad_ttc);
}

bool CheckZeroIcuNfcNormalization()
{
    using core::i18n::FormatArg;
    using core::i18n::FormatMessage;
    using core::i18n::NormalizeNfc;

    // 1. NFD Latin composition: e + U+0301 -> é, a + U+0308 -> ä.
    if (NormalizeNfc("Cafe\xCC\x81") != "Caf\xC3\xA9")
    {
        return false;
    }
    if (NormalizeNfc("Ma\xCC\x88rz") != "M\xC3\xA4rz")
    {
        return false;
    }

    // 2. Canonical combining-mark reordering: U+0301 (ccc=230) before U+0323 (ccc=220)
    //    reorders to U+0323 then U+0301 and composes a + U+0323 -> ạ (U+1EA1) + U+0301.
    if (NormalizeNfc("a\xCC\x81\xCC\xA3") != "\xE1\xBA\xA1\xCC\x81")
    {
        return false;
    }

    // 3. Algorithmic Hangul Jamo composition: ᄒ (U+1112) + ᅡ (U+1161) + ᆫ (U+11AB) -> 한 (U+D55C).
    if (NormalizeNfc("\xE1\x84\x92\xE1\x85\xA1\xE1\x86\xAB") != "\xED\x95\x9C")
    {
        return false;
    }
    // ᄀ (U+1100) + ᅡ (U+1161) -> 가 (U+AC00).
    if (NormalizeNfc("\xE1\x84\x80\xE1\x85\xA1") != "\xEA\xB0\x80")
    {
        return false;
    }

    // 4. NFC identity on already-normalized ASCII, Latin, CJK, and Cyrillic strings.
    constexpr std::string_view kAlreadyNfc =
        "Settings: Caf\xC3\xA9 \xE9\x81\x8A\xE6\x88\xB2 \xD0\x94\xD0\xB0";
    if (NormalizeNfc(kAlreadyNfc) != kAlreadyNfc || NormalizeNfc("Plain ASCII") != "Plain ASCII")
    {
        return false;
    }

    // 5. Applied automatically in ParseToml (Localization::LoadCatalog) and FormatMessage().
    Localization loc;
    if (!loc.LoadCatalog("version = 1\n[strings]\n\"nfd.key\" = \"e\xCC\x81\"\n"))
    {
        return false;
    }
    if (loc.Text("nfd.key", "") != "\xC3\xA9")
    {
        return false;
    }
    const std::array<FormatArg, 1> args{FormatArg::String("name", "a\xCC\x88")};
    const auto formatted = FormatMessage("Hi ${name}!", "en", args);
    return formatted.ok && formatted.text == "Hi \xC3\xA4!";
}

} // namespace

TEST_CASE("localization_test: catalog, hot reload, and glyphs")
{
    CHECK(CheckCatalog());
    CHECK(CheckLargeAndNestedCatalogs());
    CHECK(CheckHotReloadAndSubfolder());
    CHECK(CheckModCatalog());
    CHECK(CheckDecoder());
    CHECK(CheckGameFontCoverage());
    CHECK(CheckThirteenLocaleCorpusCoverage());
    CHECK(CheckFont());
    CHECK(CheckPackFont());
    CHECK(CheckGameFallbackMetrics());
    CHECK(CheckGameHQUpscalingAndCache());
    CHECK(CheckCustomModernTtfOverride());
    CHECK(CheckCoreI18nLocaleAndPrecedence());
    CHECK(CheckCoreI18nFormatAndPlurals());
    CHECK(CheckCoreI18nRevisionsAndRollback());
    CHECK(CheckSfntValidator());
    CHECK(CheckZeroIcuNfcNormalization());
}
