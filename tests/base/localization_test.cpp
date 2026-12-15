#include "engine/localization.h"
#include "engine/utf8.h"
#include "runtime/ui_skin.h"
#include "ui/toolkit/backend.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/draw_backend.h"
#include "ui/toolkit/theme.h"
#include "ui/toolkit/widgets.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string_view>

namespace
{
using namespace engine::ui;

constexpr std::string_view kCatalog = R"(version = 1
[strings]
"tab.game.label" = "遊戲"
"title.settings" = "設定"
"sample.replacement" = "�"
)";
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
    RemoveLastUtf8Codepoint(tail);
    return tail == "A" && NextUtf8Codepoint(kText, pos) == kReplacementCodepoint &&
           NextUtf8Codepoint(kText, pos) == kReplacementCodepoint &&
           NextUtf8Codepoint(kText, pos) == U'A' && NextUtf8Codepoint(kText, pos) == U'𠀀' &&
           pos == kText.size();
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
    engine::theme::UiTheme theme;
    constexpr std::array<std::uint8_t, 4U> kWhitePixel{255U, 255U, 255U, 255U};
    theme.skin_tex = backend.CreateTextureRgba8(1, 1, kWhitePixel);
    theme.game_skin = true;
    theme.game_style = true;
    constexpr auto kLetterIndex = static_cast<std::size_t>('A') - machine::kSkinAsciiStart;
    theme.font_ascii[kLetterIndex] = {
        .uv = {.u0 = 0.0F, .v0 = 0.0F, .u1 = 1.0F, .v1 = 1.0F, .width = 1, .height = 1},
        .advance = 6U};
    constexpr float kSize = 12.0F;
    constexpr std::string_view kText = "Aé遊𠀀";
    const auto size = MeasureUiText(canvas, kText, kSize, theme);
    const bool fitted = FitUiText(canvas, kText, kSize, size.x - kSize, theme).starts_with("Aé");
    DrawUiText(canvas, {0.0F, 0.0F}, kSize, {1.0F, 1.0F, 1.0F, 1.0F}, 1.0F, kText, theme);
    backend.EndFrame();
    const auto rendered = backend.CaptureDrawData();
    constexpr float kWidth = 36.0F;
    constexpr std::size_t kQuadVertices = 4U;
    return fitted && std::abs(size.x - kWidth) < 0.01F && std::abs(size.y - kSize) < 0.01F &&
           rendered.cmds.size() == 2U && rendered.vertices.size() == 4U * kQuadVertices;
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
    constexpr float kCellAdvance = 8.0F;
    constexpr float kTolerance = 0.01F;
    const auto normal = backend.MeasureText("ã", kCell, false);
    const auto game = backend.MeasureGameTextFallback("ã", kCell, false);
    const auto bitmap = backend.MeasureGameTextFallback("é", kCell, false);
    const auto normal_bitmap = backend.MeasureText("é", kCell, false);
    const bool advances_match = game.x > normal.x && std::abs(game.x - kCellAdvance) < 1.0F &&
                                std::abs(bitmap.x - normal_bitmap.x) < kTolerance;

    backend.AddText({}, kCell, kWhite, "ã", false);
    backend.AddGameTextFallback({}, kCell, kWhite, "ãé", false);
    backend.EndFrame();
    const auto rendered = backend.CaptureDrawData();
    constexpr std::size_t kQuad = 4U;
    if (!advances_match || rendered.vertices.size() != 3U * kQuad)
    {
        return false;
    }
    const auto* normal_vertices = rendered.vertices.data();
    const auto* game_vertices = normal_vertices + kQuad;
    const auto* bitmap_vertices = game_vertices + kQuad;
    constexpr std::size_t kBottomRight = 2U;
    const float normal_height = normal_vertices[kBottomRight].y - normal_vertices[0].y;
    const float game_height = game_vertices[kBottomRight].y - game_vertices[0].y;
    return game_height > normal_height && game_vertices[0].y >= 0.0F &&
           std::abs(game_vertices[kBottomRight].y - kCell) < kTolerance &&
           std::abs(bitmap_vertices[0].x - game.x) < kTolerance &&
           std::abs(bitmap_vertices[0].y) < kTolerance &&
           std::abs(bitmap_vertices[kBottomRight].y - kCell) < kTolerance;
}
} // namespace

int main()
{
    if (!CheckCatalog() || !CheckModCatalog())
    {
        std::fputs("Localization catalog validation failed\n", stderr);
        return 1;
    }
    if (!CheckDecoder())
    {
        std::fputs("UTF-8 scalar traversal failed\n", stderr);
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
    return 0;
}
