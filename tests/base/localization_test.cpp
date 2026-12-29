#include "../test_util.h"
#include "engine/core/text/utf8.h"
#include "engine/platform/api/handles.h"
#include "engine/platform/window/host.h"
#include "engine/ui/toolkit/backend.h"
#include "engine/ui/toolkit/canvas.h"
#include "engine/ui/toolkit/draw_backend.h"
#include "engine/ui/toolkit/font_atlas.h"
#include "engine/ui/toolkit/game_font.h"
#include "engine/ui/toolkit/localization.h"
#include "engine/ui/toolkit/theme.h"
#include "engine/ui/toolkit/widgets.h"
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

    backend.AddGameTextFallback({}, kCell, kWhite, "ãé", false);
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
}
