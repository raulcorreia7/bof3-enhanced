#include "../suite.h"
#include "../test_util.h"
#include "base/utf8.h"
#include "engine/localization.h"
#include "platform/api/handles.h"
#include "platform/window/host.h"
#include "runtime/ui_skin.h"
#include "ui/toolkit/backend.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/draw_backend.h"
#include "ui/toolkit/font_atlas.h"
#include "ui/toolkit/game_font.h"
#include "ui/toolkit/theme.h"
#include "ui/toolkit/widgets.h"
#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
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

constexpr std::string_view kSampleCjkHex =
    "3084:0000080008000FF0180828084808080808100800080008000800080000000000\n"
    "304F:0000008001000200040008001000200010000800040002000100008000000000\n"
    "305D:000007F000200040008001000200040007FC0020004000800040003E00000000\n"
    "3046:000003800040000007F008080008000800100020004000800300040000000000\n"
    "8A2D:0000400021FC11040104FB14091429242BFC2908291029602D90280E00000000\n"
    "5B9A:0000010001007FFE40024FF20100010001F0090009001100290047FE00000000\n";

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
    core::RemoveLastUTF8Codepoint(tail);
    return tail == "A" && core::NextUTF8Codepoint(kText, pos) == core::kReplacementCodepoint &&
           core::NextUTF8Codepoint(kText, pos) == core::kReplacementCodepoint &&
           core::NextUTF8Codepoint(kText, pos) == U'A' &&
           core::NextUTF8Codepoint(kText, pos) == U'𠀀' && pos == kText.size();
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
            const char32_t cp = core::NextUTF8Codepoint(sample, pos);
            if (cp == core::kReplacementCodepoint)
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

bool DownloadAndSaveGPUTarget(SDL_GPUDevice* device, SDL_GPUTexture* target, int w, int h,
                              const std::filesystem::path& out_path)
{
    constexpr Uint32 kBytesPerPixel = 4U;
    const Uint32 total_bytes = static_cast<Uint32>(w * h) * kBytesPerPixel;
    SDL_GPUTransferBufferCreateInfo tb_info{};
    tb_info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    tb_info.size = total_bytes;
    SDL_GPUTransferBuffer* transfer = SDL_CreateGPUTransferBuffer(device, &tb_info);
    if (transfer == nullptr)
    {
        return false;
    }
    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device);
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTextureRegion src{};
    src.texture = target;
    src.w = static_cast<Uint32>(w);
    src.h = static_cast<Uint32>(h);
    src.d = 1U;
    SDL_GPUTextureTransferInfo dst{};
    dst.transfer_buffer = transfer;
    dst.pixels_per_row = static_cast<Uint32>(w);
    dst.rows_per_layer = static_cast<Uint32>(h);
    SDL_DownloadFromGPUTexture(copy, &src, &dst);
    SDL_EndGPUCopyPass(copy);
    SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
    const bool waited = SDL_WaitForGPUFences(device, true, &fence, 1U);
    SDL_ReleaseGPUFence(device, fence);
    bool saved = false;
    if (waited)
    {
        void* mapped = SDL_MapGPUTransferBuffer(device, transfer, false);
        if (mapped != nullptr)
        {
            const auto* px = static_cast<const std::uint8_t*>(mapped);
            saved = platform::SaveRgba32PNG(out_path, {px, total_bytes}, w, h);
            SDL_UnmapGPUTransferBuffer(device, transfer);
        }
    }
    SDL_ReleaseGPUTransferBuffer(device, transfer);
    return saved;
}

template <typename DrawFn>
bool RenderShot(SDL_GPUDevice* device, Backend& backend, int w, int h,
                const std::filesystem::path& out_path, DrawFn&& draw_fn)
{
    SDL_GPUTextureCreateInfo tex_info{};
    tex_info.type = SDL_GPU_TEXTURETYPE_2D;
    tex_info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    tex_info.width = static_cast<Uint32>(w);
    tex_info.height = static_cast<Uint32>(h);
    tex_info.layer_count_or_depth = 1U;
    tex_info.num_levels = 1U;
    tex_info.usage = SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER;
    SDL_GPUTexture* target = SDL_CreateGPUTexture(device, &tex_info);
    if (target == nullptr)
    {
        return false;
    }
    backend.BeginFrame({static_cast<float>(w), static_cast<float>(h)});
    const Canvas canvas(&backend,
                        MakeFrame({static_cast<float>(w), static_cast<float>(h)}, 1.0F, {}));
    draw_fn(canvas);
    backend.EndFrame();

    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device);
    backend.PrepareGPU(platform::CommandBufferHandle{cmd});
    SDL_GPUColorTargetInfo color_target{};
    color_target.texture = target;
    color_target.clear_color = {0.06F, 0.08F, 0.13F, 1.0F};
    color_target.load_op = SDL_GPU_LOADOP_CLEAR;
    color_target.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &color_target, 1U, nullptr);
    backend.RenderGPU(platform::CommandBufferHandle{cmd}, platform::RenderPassHandle{pass});
    SDL_EndGPURenderPass(pass);
    SDL_GPUFence* fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cmd);
    SDL_WaitForGPUFences(device, true, &fence, 1U);
    SDL_ReleaseGPUFence(device, fence);

    const bool ok = DownloadAndSaveGPUTarget(device, target, w, h, out_path);
    SDL_ReleaseGPUTexture(device, target);
    return ok;
}

void DrawPixelShadowed(const Canvas& c, Vec2 pos, float size, Color4 fg, std::string_view text)
{
    const float off = std::max(1.0F, size / 12.0F);
    c.GameTextFallback({std::floor(pos.x + off), std::floor(pos.y + off)}, size,
                       Color(GameTextShadowColor()), text, false);
    c.GameTextFallback({std::floor(pos.x), std::floor(pos.y)}, size, Color(fg), text, false);
}

void DrawRpgPanel(const Canvas& c, const Rect& r)
{
    c.Fill(r, Color({0.095F, 0.125F, 0.215F, 0.96F}), 4.0F);
    c.Border(r, Color({0.78F, 0.72F, 0.56F, 1.0F}), 2.0F, 4.0F);
    c.Border(r.Inset(3.0F), Color({0.25F, 0.30F, 0.44F, 0.95F}), 1.0F, 2.0F);
}

void DrawFontSpecimenScene(const Canvas& c)
{
    DrawRpgPanel(c, {36, 32, 1244, 688});
    DrawPixelShadowed(c, {64, 58}, 36.0F, GameTextPaletteColor(4),
                      "BOF3 Pixel Font Specimen (8x12 Nearest)");
    DrawPixelShadowed(c, {64, 114}, 24.0F, GameTextPaletteColor(0),
                      "ASCII: ABCDEFGHIJKLMNOPQRSTUVWXYZ abcdefghijklmnopqrstuvwxyz");
    DrawPixelShadowed(c, {64, 152}, 24.0F, GameTextPaletteColor(0),
                      "Digits & Marks: 0123456789 !?.,:;'\"+-*/=()[]{}<>%&$@#");
    DrawPixelShadowed(c, {64, 200}, 24.0F, GameTextPaletteColor(3),
                      "PT/ES/FR/DE: Configurações, Opções, Poção, Español, Niño,");
    DrawPixelShadowed(c, {64, 236}, 24.0F, GameTextPaletteColor(3),
                      "             Français, Épée, Château, Straße, Grüße, Æ Ø Å");
    DrawPixelShadowed(c, {64, 282}, 24.0F, GameTextPaletteColor(6),
                      "PL/CS/RO/TR: Łódź, Żółć, Příliš, Žluťoučký, Șoșetă, Çağrı");
    DrawPixelShadowed(c, {64, 328}, 24.0F, GameTextPaletteColor(1),
                      "Cyrillic RU: Дыхание Огня III - Настройки, Дракон, Ёлка");
    DrawPixelShadowed(c, {64, 364}, 24.0F, GameTextPaletteColor(1),
                      "Greek:       ΑΒΓΔΕΘΛΞΠΣΦΨΩ αβγδεμπστφω");
    DrawPixelShadowed(c, {64, 412}, 24.0F, GameTextPaletteColor(5),
                      "CJK (.hex):  設定  やくそう  (Unifont HEX fallback, nearest)");
    DrawRpgPanel(c, {64, 468, 1216, 654});
    DrawPixelShadowed(c, {88, 486}, 24.0F, GameTextPaletteColor(4),
                      "BOF3 PS1 Text Palettes (UI_TEXT_*):");
    static constexpr std::array<std::string_view, 8> kNames{{
        "0: NORMAL (Ivory)",
        "1: STATUS (Violet)",
        "2: HIGHLIGHT (Red)",
        "3: ACCENT (Blue)",
        "4: CAUTION (Gold)",
        "5: SQUARE (Rose)",
        "6: TRIANGLE (Green)",
        "7: DIM (Slate)",
    }};
    for (int i = 0; i < 8; ++i)
    {
        const float col_x = i < 4 ? 88.0F : 640.0F;
        const float row_y = 526.0F + (static_cast<float>(i % 4) * 30.0F);
        DrawPixelShadowed(c, {col_x, row_y}, 24.0F, GameTextPaletteColor(i),
                          kNames[static_cast<std::size_t>(i)]);
    }
}

void DrawUIFontModesScene(const Canvas& c)
{
    DrawRpgPanel(c, {24, 44, 424, 676});
    DrawRpgPanel(c, {440, 44, 840, 676});
    DrawRpgPanel(c, {856, 44, 1256, 676});
    ui::UITheme pixel_theme;
    pixel_theme.ui_font = ui::UIFontMode::Pixel;
    ui::UITheme hq_theme;
    hq_theme.ui_font = ui::UIFontMode::GameHQ;
    ui::UITheme modern_theme;
    modern_theme.ui_font = ui::UIFontMode::Modern;
    static constexpr std::array<std::string_view, 8> kRows{{
        "Configurações / Settings",
        "Idioma: Português (BR)",
        "Fonte UI: BOF3 Pixel / HQ",
        "Erva / Poção / Sopro de Fogo",
        "Дракон: Настройки игры",
        "Français: Épée légendaire",
        "Español: ¡Buena suerte, Ryu!",
        "CJK (.hex): 設定  やくそう",
    }};
    DrawUIText(c, {40, 74}, 20.0F, GameTextPaletteColor(4), 1.0F, "pixel (1x BOF3)", pixel_theme);
    DrawUIText(c, {456, 74}, 20.0F, GameTextPaletteColor(4), 1.0F, "game_hq (2x Scale2x)",
               hq_theme);
    DrawUIText(c, {872, 74}, 20.0F, GameTextPaletteColor(4), 1.0F, "modern (Inter TTF)",
               modern_theme);
    for (std::size_t i = 0; i < kRows.size(); ++i)
    {
        const float y = 136.0F + (static_cast<float>(i) * 62.0F);
        if (i == 2U)
        {
            const auto hl = Color({0.20F, 0.28F, 0.48F, 0.85F});
            c.Fill({36, y - 8.0F, 412, y + 36.0F}, hl, 3.0F);
            c.Fill({452, y - 8.0F, 828, y + 36.0F}, hl, 3.0F);
            c.Fill({868, y - 8.0F, 1244, y + 36.0F}, hl, 3.0F);
        }
        const auto fg = GameTextPaletteColor(i == 2U ? 4 : 0);
        DrawUIText(c, {44, y}, 20.0F, fg, 1.0F, kRows[i], pixel_theme);
        DrawUIText(c, {460, y}, 20.0F, fg, 1.0F, kRows[i], hq_theme);
        DrawUIText(c, {876, y}, 20.0F, fg, 1.0F, kRows[i], modern_theme);
    }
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
    // 3. Removing custom fonts hot-reloads cleanly back to built-in Inter.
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

void DrawDialogueL10nScene(const Canvas& c)
{
    c.FillMultiColor({0, 0, 1280, 720}, Color({0.09F, 0.14F, 0.22F, 1.0F}),
                     Color({0.12F, 0.18F, 0.28F, 1.0F}), Color({0.04F, 0.06F, 0.10F, 1.0F}),
                     Color({0.05F, 0.08F, 0.13F, 1.0F}));
    DrawRpgPanel(c, {64, 56, 560, 318});
    DrawPixelShadowed(c, {96, 82}, 24.0F, GameTextPaletteColor(4), "ITEMS (game.item.*)");
    DrawPixelShadowed(c, {96, 126}, 24.0F, GameTextPaletteColor(0), "1. Erva                 x12");
    DrawPixelShadowed(c, {96, 162}, 24.0F, GameTextPaletteColor(0), "2. Poção de Cura         x5");
    DrawPixelShadowed(c, {96, 198}, 24.0F, GameTextPaletteColor(6), "3. Espada do Dragão      x1");
    DrawPixelShadowed(c, {96, 234}, 24.0F, GameTextPaletteColor(3), "4. Sopro de Fogo      16 AP");
    DrawPixelShadowed(c, {96, 270}, 24.0F, GameTextPaletteColor(2), "5. やくそう (HEX)        x3");

    DrawRpgPanel(c, {656, 56, 1216, 318});
    DrawPixelShadowed(c, {688, 82}, 24.0F, GameTextPaletteColor(4), "BATTLE & MASTERS");
    DrawPixelShadowed(c, {688, 126}, 24.0F, GameTextPaletteColor(2), "Goo King     HP 1240");
    DrawPixelShadowed(c, {688, 162}, 24.0F, GameTextPaletteColor(1), "STATUS: Veneno / Sono");
    DrawPixelShadowed(c, {688, 198}, 24.0F, GameTextPaletteColor(0), "Master: Bunyan (Mestre)");
    DrawPixelShadowed(c, {688, 234}, 24.0F, GameTextPaletteColor(7), "Area: Floresta de Cedar");

    DrawRpgPanel(c, {64, 430, 1216, 658});
    DrawPixelShadowed(c, {104, 460}, 36.0F, GameTextPaletteColor(4), "Ryu");
    float cursor_x = 104.0F;
    const auto append_span = [&](std::string_view text, int palette)
    {
        DrawPixelShadowed(c, {cursor_x, 514}, 36.0F, GameTextPaletteColor(palette), text);
        cursor_x += c.MeasureGameTextFallback(text, 36.0F, false).x;
    };
    append_span("¡Cuidado! O ", 0);
    append_span("Dragão Vermelho", 2);
    append_span(" usou ", 0);
    append_span("Sopro Flamejante!", 3);
    DrawPixelShadowed(c, {104, 574}, 24.0F, GameTextPaletteColor(0),
                      "Hot-reload active: edit localization/*.toml and save to update.");
    DrawPixelShadowed(c, {104, 610}, 24.0F, GameTextPaletteColor(6),
                      "Russian: Дракон атакует!   Français: Épée prête!   PL: Łódź!");
}

int RenderVulkanShots(const std::filesystem::path& out_dir)
{
    std::error_code ec;
    std::filesystem::create_directories(out_dir, ec);
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
    if (!SDL_Init(SDL_INIT_VIDEO))
    {
        std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    SDL_GPUDevice* device = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV, false, "vulkan");
    if (device == nullptr)
    {
        std::fprintf(stderr, "SDL_CreateGPUDevice failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    Localization locale;
    (void)locale.ApplyModCatalog(kCatalog, kSampleCjkHex);
    Backend backend(&locale);
    if (!backend.InitGPU(
            {}, platform::GpuDeviceHandle{device},
            static_cast<platform::TextureFormat>(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM)))
    {
        std::fprintf(stderr, "Backend::InitGpu failed\n");
        SDL_DestroyGPUDevice(device);
        SDL_Quit();
        return 1;
    }

    constexpr int kW = 1280;
    constexpr int kH = 720;
    const bool s1 = RenderShot(device, backend, kW, kH, out_dir / "bof3_font_specimen.png",
                               DrawFontSpecimenScene);
    const bool s2 = RenderShot(device, backend, kW, kH, out_dir / "bof3_ui_font_modes.png",
                               DrawUIFontModesScene);
    const bool s3 = RenderShot(device, backend, kW, kH, out_dir / "bof3_ingame_dialogue_l10n.png",
                               DrawDialogueL10nScene);

    backend.Shutdown();
    SDL_DestroyGPUDevice(device);
    SDL_Quit();
    if (!s1 || !s2 || !s3)
    {
        std::fprintf(stderr, "Failed to render one or more Vulkan screenshots\n");
        return 1;
    }
    std::printf("Saved 3 offscreen Vulkan screenshots to %s\n", out_dir.string().c_str());
    return 0;
}
} // namespace

namespace
{
int RunTest(int argc, char** argv)
{
    if (argc == 3 && std::string_view(argv[1]) == "--render-shots")
    {
        return RenderVulkanShots(argv[2]);
    }
    if (!CheckCatalog() || !CheckLargeAndNestedCatalogs() || !CheckHotReloadAndSubfolder() ||
        !CheckModCatalog())
    {
        std::fputs("Localization catalog validation failed\n", stderr);
        return 1;
    }
    if (!CheckDecoder())
    {
        std::fputs("UTF-8 scalar traversal failed\n", stderr);
        return 1;
    }
    if (!CheckGameFontCoverage() || !CheckThirteenLocaleCorpusCoverage())
    {
        std::fputs("Built-in BOF3 pixel font coverage failed\n", stderr);
        return 1;
    }
    if (!CheckFont() || !CheckPackFont())
    {
        std::fputs("Overlay bitmap fallback failed\n", stderr);
        return 1;
    }
    if (!CheckGameFallbackMetrics())
    {
        std::fputs("Disc-style fallback metrics failed\n", stderr);
        return 1;
    }
    if (!CheckGameHQUpscalingAndCache())
    {
        std::fputs("Game HQ 2x glyph upscaling or cache invalidation failed\n", stderr);
        return 1;
    }
    if (!CheckCustomModernTtfOverride())
    {
        std::fputs("Custom modern TTF override validation or fallback failed\n", stderr);
        return 1;
    }
    return 0;
}

const test_suite::Entry kEntry{"localization_test", RunTest};

} // namespace
