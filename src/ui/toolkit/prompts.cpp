#include "ui/toolkit/prompts.h"

#include "base/text/strings.h"
#include "engine/input/keybindings.h"
#include "platform/api/events.h"
#include "platform/api/host_os.h"
#include "runtime/ui_skin.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/draw_backend.h"
#include "ui/toolkit/nav_input.h"
#include "ui/toolkit/theme.h"
#include "ui/toolkit/widgets.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ui
{
using namespace runtime;

namespace
{
constexpr float kKeycapPadFrac = 0.45F;
constexpr float kKeycapPadTotalFrac = kKeycapPadFrac * 2.0F;
constexpr float kKeycapMinWidthFrac = 1.6F;
constexpr float kKeycapRadiusFrac = 0.25F;
constexpr float kChipHeightFrac = 1.3F;
constexpr float kChipSpacingFrac = 0.2F;
constexpr float kHintGapFrac = 1.4F;
constexpr float kHintLabelGapFrac = 0.4F;
constexpr float kCenterFrac = 0.5F;
constexpr float kGameChipPadPx = 6.0F;
constexpr float kGameChipMinPx = 14.0F;

constexpr Color32 kNeutral = Rgba32(232U, 234U, 240U, 255U);
constexpr Color32 kKeycapFill = Rgba32(60U, 64U, 74U, 255U);
constexpr Color32 kKeycapBorder = Rgba32(150U, 156U, 170U, 255U);
constexpr Color32 kBlue = Rgba32(110U, 168U, 232U, 255U);
constexpr Color32 kRed = Rgba32(240U, 92U, 96U, 255U);
constexpr Color32 kPink = Rgba32(228U, 132U, 196U, 255U);
constexpr Color32 kGreen = Rgba32(92U, 204U, 152U, 255U);
constexpr Color32 kXGreen = Rgba32(108U, 192U, 72U, 255U);
constexpr Color32 kXYellow = Rgba32(244U, 200U, 52U, 255U);

constexpr char32_t kGlyphDefaultFace = 0x21D3;
constexpr char32_t kGlyphDefaultPlain = 0x21CE;

std::string UTF8(char32_t cp)
{
    std::string out;
    core::AppendUTF8(out, cp);
    return out;
}

struct Face
{
    char32_t glyph;
    Color32 color;
};

Face FaceFor(platform::GamepadButtonLabel label, bool xbox)
{
    struct Entry
    {
        platform::GamepadButtonLabel label;
        char32_t glyph;
        Color32 color;
        bool xbox_only;
    };

    static constexpr std::array<Entry, 7> kFaces = {{
        {platform::GamepadButtonLabel::Cross, 0x21E3, kBlue, false},
        {platform::GamepadButtonLabel::Circle, 0x21E2, kRed, false},
        {platform::GamepadButtonLabel::Square, 0x21E0, kPink, false},
        {platform::GamepadButtonLabel::Triangle, 0x21E1, kGreen, false},
        {platform::GamepadButtonLabel::B, 0x21D2, kRed, true},
        {platform::GamepadButtonLabel::X, 0x21D0, kBlue, true},
        {platform::GamepadButtonLabel::Y, 0x21D1, kXYellow, true},
    }};
    for (const Entry& e : kFaces)
    {
        if (e.label == label)
        {
            return {e.glyph, (!e.xbox_only || xbox) ? e.color : kNeutral};
        }
    }
    return {kGlyphDefaultFace, xbox ? kXGreen : kNeutral};
}

struct FamilyGlyphs
{
    char32_t left_shoulder;
    char32_t right_shoulder;
    char32_t left_trigger;
    char32_t right_trigger;
    char32_t start;
    char32_t select;
};

constexpr std::array<FamilyGlyphs, 3> kFamilies = {{
    {0x21B0, 0x21B1, 0x21B2, 0x21B3, 0x21E8, 0x21E6},
    {0x2198, 0x2199, 0x2196, 0x2197, 0x21FB, 0x21FA},
    {0x219C, 0x219D, 0x219A, 0x219B, 0x21FE, 0x21FD},
}};

std::size_t DeviceFamilyIndex(Device d) noexcept
{
    if (d == Device::PlayStation)
    {
        return 0U;
    }
    return d == Device::Switch ? 2U : 1U;
}

struct FaceTokenInfo
{
    PadToken token;
    platform::GamepadButton button;
};

constexpr std::array<FaceTokenInfo, 4> kFaceTokens = {{
    {PadToken::East, platform::GamepadButton::East},
    {PadToken::South, platform::GamepadButton::South},
    {PadToken::North, platform::GamepadButton::North},
    {PadToken::West, platform::GamepadButton::West},
}};

struct PlainTokenInfo
{
    PadToken token;
    char32_t glyph;
    int symbol_index;
    const char* game_label;
};

constexpr std::array<PlainTokenInfo, 15> kPlainTokens = {{
    {PadToken::DpadUp, 0x219F, 0, ""},
    {PadToken::DpadDown, 0x21A1, 1, ""},
    {PadToken::DpadLeft, 0x219E, 2, ""},
    {PadToken::DpadRight, 0x21A0, 3, ""},
    {PadToken::LeftStick, 0x21BA, -1, "L3"},
    {PadToken::RightStick, 0x21BB, -1, "R3"},
    {PadToken::Guide, 0x21F9, -1, "HOME"},
    {PadToken::LeftStickUp, 0x21BE, -1, "LS"},
    {PadToken::LeftStickDown, 0x21C2, -1, "LS"},
    {PadToken::LeftStickLeft, 0x21BC, -1, "LS"},
    {PadToken::LeftStickRight, 0x21C0, -1, "LS"},
    {PadToken::RightStickUp, 0x21BF, -1, "RS"},
    {PadToken::RightStickDown, 0x21C3, -1, "RS"},
    {PadToken::RightStickLeft, 0x21BD, -1, "RS"},
    {PadToken::RightStickRight, 0x21C1, -1, "RS"},
}};

struct FamilyTokenInfo
{
    PadToken token;
    char32_t FamilyGlyphs::* field;
    const char* game_label;
};

constexpr std::array<FamilyTokenInfo, 6> kFamilyTokens = {{
    {PadToken::LeftShoulder, &FamilyGlyphs::left_shoulder, "L1"},
    {PadToken::RightShoulder, &FamilyGlyphs::right_shoulder, "R1"},
    {PadToken::LeftTrigger, &FamilyGlyphs::left_trigger, "L2"},
    {PadToken::RightTrigger, &FamilyGlyphs::right_trigger, "R2"},
    {PadToken::Start, &FamilyGlyphs::start, "START"},
    {PadToken::Back, &FamilyGlyphs::select, "SELECT"},
}};

const runtime::SkinUvRect* FindSkinGlyph(std::span<const runtime::SkinUvRect> table,
                                         int idx) noexcept
{
    if (idx >= 0 && std::cmp_less(idx, table.size()) &&
        table[static_cast<std::size_t>(idx)].Valid())
    {
        return &table[static_cast<std::size_t>(idx)];
    }
    return nullptr;
}

std::string_view GameChipLabel(const Chip& chip) noexcept
{
    return !chip.text.empty() ? std::string_view(chip.text) : std::string_view(chip.game_label);
}

bool IsIconOnlyChip(const Chip& chip) noexcept
{
    return !chip.keycap && chip.game_symbol_index < 0;
}

float GameChipWidth(const Canvas& c, const Chip& chip, float size, const ui::UITheme& theme)
{
    if (IsIconOnlyChip(chip))
    {
        return c.Measure(chip.text, size, true).x;
    }
    const auto sf = static_cast<float>(GameFontScale(c, size));
    const float pad = sf * kGameChipPadPx;
    const float min_w = sf * kGameChipMinPx;
    if (const runtime::SkinUvRect* uv = FindSkinGlyph(theme.font_symbols, chip.game_symbol_index);
        uv != nullptr)
    {
        return std::max((static_cast<float>(uv->width) * sf) + pad, min_w);
    }
    return std::max(MeasureUIText(c, GameChipLabel(chip), size, theme, true).x + pad, min_w);
}

float DrawGameChip(const Canvas& c, Vec2 pos, float chip_h, float size, const Chip& chip,
                   const ui::UITheme& theme)
{
    if (IsIconOnlyChip(chip))
    {
        const Vec2 t = c.Measure(chip.text, size, true);
        c.Text({pos.x, pos.y + ((chip_h - t.y) * kCenterFrac)}, size, chip.color, chip.text, true);
        return t.x;
    }
    const auto sf = static_cast<float>(GameFontScale(c, size));
    const float w = GameChipWidth(c, chip, size, theme);
    const Rect r{std::floor(pos.x), std::floor(pos.y), std::floor(pos.x + w),
                 std::floor(pos.y + chip_h)};
    DrawGameSubBox(c, r, theme, 1.0F, false, false);
    if (const runtime::SkinUvRect* uv = FindSkinGlyph(theme.font_symbols, chip.game_symbol_index);
        uv != nullptr)
    {
        const float gw = static_cast<float>(uv->width) * sf;
        const float gh = static_cast<float>(uv->height) * sf;
        const float gx = std::floor(r.x0 + ((r.W() - gw) * kCenterFrac));
        const float gy = std::floor(r.y0 + ((r.H() - gh) * kCenterFrac));
        c.Image(theme.skin_tex, {gx, gy, gx + gw, gy + gh}, {uv->u0, uv->v0}, {uv->u1, uv->v1},
                Color(theme.text_primary));
        return w;
    }
    const std::string_view label = GameChipLabel(chip);
    const Vec2 lt = MeasureUIText(c, label, size, theme, true);
    DrawUIText(c, {r.x0 + ((r.W() - lt.x) * kCenterFrac), r.y0 + ((r.H() - lt.y) * kCenterFrac)},
               size, theme.text_primary, 1.0F, label, theme, true);
    return w;
}

float DrawModernChip(const Canvas& c, Vec2 pos, float chip_h, float size, const Chip& chip)
{
    const Vec2 t = c.Measure(chip.text, size, true);
    if (chip.keycap)
    {
        const float radius = size * kKeycapRadiusFrac;
        const float w = std::max(t.x + (size * kKeycapPadTotalFrac), size * kKeycapMinWidthFrac);
        const Rect r{pos.x, pos.y, pos.x + w, pos.y + chip_h};
        c.Fill(r, kKeycapFill, radius);
        c.Border(r, kKeycapBorder, 1.0F, radius);
        c.Text({pos.x + ((w - t.x) * kCenterFrac), pos.y + ((chip_h - t.y) * kCenterFrac)}, size,
               chip.color, chip.text, true);
        return w;
    }
    c.Text({pos.x, pos.y + ((chip_h - t.y) * kCenterFrac)}, size, chip.color, chip.text, true);
    return t.x;
}

void DrawHintLabel(const Canvas& c, Vec2 pos, float row_h, float size, Vec2 lt, Color4 label_col,
                   std::string_view label, const ui::UITheme* ui_theme)
{
    if (ui_theme != nullptr)
    {
        DrawUIText(c, {pos.x, pos.y + ((row_h - lt.y) * kCenterFrac)}, size, label_col, 1.0F, label,
                   *ui_theme);
        return;
    }
    c.Text({pos.x, pos.y + ((row_h - size) * kCenterFrac)}, size, Color(label_col), label);
}

platform::GamepadType RepresentativeType(Device device)
{
    static constexpr std::array<platform::GamepadType, 3> kTypes = {
        platform::GamepadType::PS5, platform::GamepadType::XboxOne,
        platform::GamepadType::NintendoSwitchPro};
    return kTypes[DeviceFamilyIndex(device)];
}

std::string_view EncodeUtf8Stack(char32_t cp, std::array<char, 4>& buf) noexcept
{
    if (cp <= 0x7FU)
    {
        buf[0] = static_cast<char>(cp);
        return {buf.data(), 1U};
    }
    if (cp <= 0x7FFU)
    {
        buf[0] = static_cast<char>(0xC0U | ((cp >> 6U) & 0x1FU));
        buf[1] = static_cast<char>(0x80U | (cp & 0x3FU));
        return {buf.data(), 2U};
    }
    if (cp <= 0xFFFFU)
    {
        buf[0] = static_cast<char>(0xE0U | ((cp >> 12U) & 0x0FU));
        buf[1] = static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU));
        buf[2] = static_cast<char>(0x80U | (cp & 0x3FU));
        return {buf.data(), 3U};
    }
    buf[0] = static_cast<char>(0xF0U | ((cp >> 18U) & 0x07U));
    buf[1] = static_cast<char>(0x80U | ((cp >> 12U) & 0x3FU));
    buf[2] = static_cast<char>(0x80U | ((cp >> 6U) & 0x3FU));
    buf[3] = static_cast<char>(0x80U | (cp & 0x3FU));
    return {buf.data(), 4U};
}

std::string_view TrimAscii(std::string_view s) noexcept
{
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t'))
    {
        s.remove_prefix(1U);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t'))
    {
        s.remove_suffix(1U);
    }
    return s;
}

bool EqualsAsciiIgnoreCase(std::string_view a, std::string_view b) noexcept
{
    if (a.size() != b.size())
    {
        return false;
    }
    for (std::size_t i = 0U; i < a.size(); ++i)
    {
        unsigned char ca = static_cast<unsigned char>(a[i]);
        unsigned char cb = static_cast<unsigned char>(b[i]);
        if (ca >= 'A' && ca <= 'Z')
        {
            ca = static_cast<unsigned char>(ca - 'A' + 'a');
        }
        if (cb >= 'A' && cb <= 'Z')
        {
            cb = static_cast<unsigned char>(cb - 'A' + 'a');
        }
        if (ca != cb)
        {
            return false;
        }
    }
    return true;
}

struct ChipView
{
    std::string_view text;
    Color32 color = 0;
    bool keycap = false;
    int game_symbol_index = -1;
    std::string_view game_label;
};

struct ChipStack
{
    static constexpr std::size_t kMaxChips = 4U;
    std::array<ChipView, kMaxChips> chips{};
    std::array<std::array<char, 4>, kMaxChips> utf8{};
    std::size_t count = 0U;

    void Clear() noexcept { count = 0U; }

    [[nodiscard]] bool Full() const noexcept { return count >= kMaxChips; }

    [[nodiscard]] std::span<const ChipView> Span() const noexcept { return {chips.data(), count}; }

    void PushKey(std::string_view name) noexcept
    {
        if (Full())
        {
            return;
        }

        struct KeyAlias
        {
            std::string_view lower;
            char32_t glyph;
            int sym;
        };

        static constexpr std::array<KeyAlias, 4> kArrows = {{
            {"up", 0x2191, 0},
            {"down", 0x2193, 1},
            {"left", 0x2190, 2},
            {"right", 0x2192, 3},
        }};
        for (const KeyAlias& a : kArrows)
        {
            if (EqualsAsciiIgnoreCase(name, a.lower))
            {
                chips[count] =
                    ChipView{EncodeUtf8Stack(a.glyph, utf8[count]), kNeutral, true, a.sym, {}};
                ++count;
                return;
            }
        }
        const std::string_view label =
            EqualsAsciiIgnoreCase(name, "return") ? std::string_view("Enter") : name;
        chips[count] = ChipView{label, kNeutral, true, -1, label};
        ++count;
    }

    void PushPad(Device device, PadToken token) noexcept
    {
        if (Full())
        {
            return;
        }
        for (const FaceTokenInfo& ft : kFaceTokens)
        {
            if (ft.token == token)
            {
                const auto label =
                    platform::HostOs().ButtonLabelForType(RepresentativeType(device), ft.button);
                const Face f = FaceFor(label, device == Device::Xbox);
                chips[count] =
                    ChipView{EncodeUtf8Stack(f.glyph, utf8[count]), f.color, false, -1, {}};
                ++count;
                return;
            }
        }
        const FamilyGlyphs& fam = kFamilies[DeviceFamilyIndex(device)];
        for (const FamilyTokenInfo& fam_tok : kFamilyTokens)
        {
            if (fam_tok.token == token)
            {
                chips[count] = ChipView{EncodeUtf8Stack(fam.*(fam_tok.field), utf8[count]),
                                        kNeutral, false, -1, fam_tok.game_label};
                ++count;
                return;
            }
        }
        for (const PlainTokenInfo& pt : kPlainTokens)
        {
            if (pt.token == token)
            {
                chips[count] = ChipView{EncodeUtf8Stack(pt.glyph, utf8[count]), kNeutral, false,
                                        pt.symbol_index, pt.game_label};
                ++count;
                return;
            }
        }
        chips[count] =
            ChipView{EncodeUtf8Stack(kGlyphDefaultPlain, utf8[count]), kNeutral, false, -1, "?"};
        ++count;
    }

    void PushSpec(std::string_view spec, Device device) noexcept
    {
        std::size_t start = 0U;
        while (start < spec.size() && !Full())
        {
            const std::size_t plus = spec.find('+', start);
            const std::string_view raw = plus == std::string_view::npos
                                             ? spec.substr(start)
                                             : spec.substr(start, plus - start);
            const std::string_view part = TrimAscii(raw);
            if (!part.empty())
            {
                if (device == Device::Keyboard)
                {
                    PushKey(part);
                }
                else
                {
                    PushPad(device, ParsePadToken(part));
                }
            }
            if (plus == std::string_view::npos)
            {
                break;
            }
            start = plus + 1U;
        }
    }

    void BuildHint(const HintSpec& hint, const Keybindings& bindings, Device device) noexcept
    {
        Clear();
        for (const NavKey k : hint.nav)
        {
            if (k != NavKey::Count)
            {
                const NavBinding& b = kNavBindings[static_cast<std::size_t>(k)];
                if (device == Device::Keyboard)
                {
                    if (!b.key.empty())
                    {
                        PushKey(b.key);
                    }
                }
                else if (b.pad != PadToken::None)
                {
                    PushPad(device, b.pad);
                }
            }
        }
        if (hint.action != InputAction::Count)
        {
            Clear();
            const auto idx = static_cast<std::size_t>(hint.action);
            const auto& list = device == Device::Keyboard ? bindings.keys[idx] : bindings.pad[idx];
            if (!list.empty())
            {
                PushSpec(list.front(), device);
            }
        }
        if (hint.literal != nullptr && device == Device::Keyboard)
        {
            PushKey(hint.literal);
        }
    }
};
} // namespace

Chip KeyChip(std::string_view name)
{
    struct KeyAlias
    {
        std::string_view lower;
        char32_t glyph;
        int sym;
    };

    static constexpr std::array<KeyAlias, 4> kArrows = {{
        {"up", 0x2191, 0},
        {"down", 0x2193, 1},
        {"left", 0x2190, 2},
        {"right", 0x2192, 3},
    }};
    const std::string lower = core::LowerAscii(name);
    for (const KeyAlias& a : kArrows)
    {
        if (lower == a.lower)
        {
            return Chip{UTF8(a.glyph), kNeutral, true, a.sym, {}};
        }
    }
    const std::string label = lower == "return" ? std::string("Enter") : std::string(name);
    return Chip{label, kNeutral, true, -1, label};
}

Chip PadChip(Device device, PadToken token)
{
    for (const FaceTokenInfo& ft : kFaceTokens)
    {
        if (ft.token == token)
        {
            const auto label =
                platform::HostOs().ButtonLabelForType(RepresentativeType(device), ft.button);
            const Face f = FaceFor(label, device == Device::Xbox);
            return Chip{UTF8(f.glyph), f.color, false, -1, {}};
        }
    }
    const FamilyGlyphs& fam = kFamilies[DeviceFamilyIndex(device)];
    for (const FamilyTokenInfo& fam_tok : kFamilyTokens)
    {
        if (fam_tok.token == token)
        {
            return Chip{UTF8(fam.*(fam_tok.field)), kNeutral, false, -1, fam_tok.game_label};
        }
    }
    for (const PlainTokenInfo& pt : kPlainTokens)
    {
        if (pt.token == token)
        {
            return Chip{UTF8(pt.glyph), kNeutral, false, pt.symbol_index, pt.game_label};
        }
    }
    return Chip{UTF8(kGlyphDefaultPlain), kNeutral, false, -1, "?"};
}

std::vector<Chip> NavChips(NavKey key, Device device)
{
    const NavBinding& b = kNavBindings[static_cast<std::size_t>(key)];
    if (device == Device::Keyboard)
    {
        return b.key.empty() ? std::vector<Chip>{} : std::vector<Chip>{KeyChip(b.key)};
    }
    return b.pad == PadToken::None ? std::vector<Chip>{}
                                   : std::vector<Chip>{PadChip(device, b.pad)};
}

std::vector<Chip> SpecChips(std::string_view spec, Device device)
{
    std::vector<Chip> out;
    for (const std::string_view part : core::SplitTrimmed(spec, '+', false))
    {
        out.push_back(device == Device::Keyboard ? KeyChip(part)
                                                 : PadChip(device, ParsePadToken(part)));
    }
    return out;
}

std::vector<Chip> BindingChips(const Keybindings& bindings, InputAction action, Device device)
{
    const auto idx = static_cast<std::size_t>(action);
    const auto& list = device == Device::Keyboard ? bindings.keys[idx] : bindings.pad[idx];
    return list.empty() ? std::vector<Chip>{} : SpecChips(list.front(), device);
}

std::vector<Chip> HintChips(const HintSpec& hint, const Keybindings& bindings, Device device)
{
    std::vector<Chip> out;
    for (const NavKey k : hint.nav)
    {
        if (k != NavKey::Count)
        {
            const auto c = NavChips(k, device);
            out.insert(out.end(), c.begin(), c.end());
        }
    }
    if (hint.action != InputAction::Count)
    {
        out = BindingChips(bindings, hint.action, device);
    }
    if (hint.literal != nullptr && device == Device::Keyboard)
    {
        out.push_back(KeyChip(hint.literal));
    }
    return out;
}

float ChipsWidth(const Canvas& c, std::span<const Chip> chips, float size,
                 const ui::UITheme* ui_theme)
{
    const bool gs = ui_theme != nullptr && ui_theme->HasGameStyle();
    float w = 0.0F;
    const float spacing = size * kChipSpacingFrac;
    for (const Chip& chip : chips)
    {
        if (gs)
        {
            w += GameChipWidth(c, chip, size, *ui_theme);
        }
        else
        {
            const float tw = c.Measure(chip.text, size, true).x;
            w += chip.keycap
                     ? std::max(tw + (size * kKeycapPadTotalFrac), size * kKeycapMinWidthFrac)
                     : tw;
        }
        w += spacing;
    }
    return std::max(0.0F, w - spacing);
}

float DrawChips(const Canvas& c, Vec2 pos, float size, std::span<const Chip> chips,
                const ui::UITheme* ui_theme)
{
    const bool gs = ui_theme != nullptr && ui_theme->HasGameStyle();
    float x = pos.x;
    const float chip_h = size * kChipHeightFrac;
    const float spacing = size * kChipSpacingFrac;
    for (const Chip& chip : chips)
    {
        x += (gs ? DrawGameChip(c, {x, pos.y}, chip_h, size, chip, *ui_theme)
                 : DrawModernChip(c, {x, pos.y}, chip_h, size, chip)) +
             spacing;
    }
    return x - pos.x;
}

float GameChipWidthView(const Canvas& c, const ChipView& chip, float size, const ui::UITheme& theme)
{
    if (!chip.keycap && chip.game_symbol_index < 0)
    {
        return c.Measure(chip.text, size, true).x;
    }
    const auto sf = static_cast<float>(GameFontScale(c, size));
    const float pad = sf * kGameChipPadPx;
    const float min_w = sf * kGameChipMinPx;
    if (const runtime::SkinUvRect* uv = FindSkinGlyph(theme.font_symbols, chip.game_symbol_index);
        uv != nullptr)
    {
        return std::max((static_cast<float>(uv->width) * sf) + pad, min_w);
    }
    const std::string_view label = !chip.text.empty() ? chip.text : chip.game_label;
    return std::max(MeasureUIText(c, label, size, theme, true).x + pad, min_w);
}

float DrawGameChipView(const Canvas& c, Vec2 pos, float chip_h, float size, const ChipView& chip,
                       const ui::UITheme& theme)
{
    if (!chip.keycap && chip.game_symbol_index < 0)
    {
        const Vec2 t = c.Measure(chip.text, size, true);
        c.Text({pos.x, pos.y + ((chip_h - t.y) * kCenterFrac)}, size, chip.color, chip.text, true);
        return t.x;
    }
    const auto sf = static_cast<float>(GameFontScale(c, size));
    const float w = GameChipWidthView(c, chip, size, theme);
    const Rect r{std::floor(pos.x), std::floor(pos.y), std::floor(pos.x + w),
                 std::floor(pos.y + chip_h)};
    DrawGameSubBox(c, r, theme, 1.0F, false, false);
    if (const runtime::SkinUvRect* uv = FindSkinGlyph(theme.font_symbols, chip.game_symbol_index);
        uv != nullptr)
    {
        const float gw = static_cast<float>(uv->width) * sf;
        const float gh = static_cast<float>(uv->height) * sf;
        const float gx = std::floor(r.x0 + ((r.W() - gw) * kCenterFrac));
        const float gy = std::floor(r.y0 + ((r.H() - gh) * kCenterFrac));
        c.Image(theme.skin_tex, {gx, gy, gx + gw, gy + gh}, {uv->u0, uv->v0}, {uv->u1, uv->v1},
                Color(theme.text_primary));
        return w;
    }
    const std::string_view label = !chip.text.empty() ? chip.text : chip.game_label;
    const Vec2 lt = MeasureUIText(c, label, size, theme, true);
    DrawUIText(c, {r.x0 + ((r.W() - lt.x) * kCenterFrac), r.y0 + ((r.H() - lt.y) * kCenterFrac)},
               size, theme.text_primary, 1.0F, label, theme, true);
    return w;
}

float DrawModernChipView(const Canvas& c, Vec2 pos, float chip_h, float size, const ChipView& chip)
{
    const Vec2 t = c.Measure(chip.text, size, true);
    if (chip.keycap)
    {
        const float radius = size * kKeycapRadiusFrac;
        const float w = std::max(t.x + (size * kKeycapPadTotalFrac), size * kKeycapMinWidthFrac);
        const Rect r{pos.x, pos.y, pos.x + w, pos.y + chip_h};
        c.Fill(r, kKeycapFill, radius);
        c.Border(r, kKeycapBorder, 1.0F, radius);
        c.Text({pos.x + ((w - t.x) * kCenterFrac), pos.y + ((chip_h - t.y) * kCenterFrac)}, size,
               chip.color, chip.text, true);
        return w;
    }
    c.Text({pos.x, pos.y + ((chip_h - t.y) * kCenterFrac)}, size, chip.color, chip.text, true);
    return t.x;
}

float ChipsWidthView(const Canvas& c, std::span<const ChipView> chips, float size,
                     const ui::UITheme* ui_theme)
{
    const bool gs = ui_theme != nullptr && ui_theme->HasGameStyle();
    float w = 0.0F;
    const float spacing = size * kChipSpacingFrac;
    for (const ChipView& chip : chips)
    {
        if (gs)
        {
            w += GameChipWidthView(c, chip, size, *ui_theme);
        }
        else
        {
            const float tw = c.Measure(chip.text, size, true).x;
            w += chip.keycap
                     ? std::max(tw + (size * kKeycapPadTotalFrac), size * kKeycapMinWidthFrac)
                     : tw;
        }
        w += spacing;
    }
    return std::max(0.0F, w - spacing);
}

float DrawChipsView(const Canvas& c, Vec2 pos, float size, std::span<const ChipView> chips,
                    const ui::UITheme* ui_theme)
{
    const bool gs = ui_theme != nullptr && ui_theme->HasGameStyle();
    float x = pos.x;
    const float chip_h = size * kChipHeightFrac;
    const float spacing = size * kChipSpacingFrac;
    for (const ChipView& chip : chips)
    {
        x += (gs ? DrawGameChipView(c, {x, pos.y}, chip_h, size, chip, *ui_theme)
                 : DrawModernChipView(c, {x, pos.y}, chip_h, size, chip)) +
             spacing;
    }
    return x - pos.x;
}

Rect DrawHints(const Canvas& c, const Rect& area, float size, std::span<const HintSpec> hints,
               const Keybindings& bindings, Device device, bool draw, const ui::UITheme* ui_theme)
{
    const float gap = size * kHintGapFrac;
    const float label_gap = size * kHintLabelGapFrac;
    float x = area.x0;
    const float row_h = size * kChipHeightFrac;
    const float y = area.y0 + ((area.H() - row_h) * kCenterFrac);
    const Color4 label_col = ui_theme != nullptr ? ui_theme->text_secondary : ui::kTextSecondary;
    ChipStack stack;
    for (const HintSpec& h : hints)
    {
        stack.BuildHint(h, bindings, device);
        if (stack.count == 0U)
        {
            continue;
        }
        const std::span<const ChipView> chips = stack.Span();
        const float cw = ChipsWidthView(c, chips, size, ui_theme);
        const Vec2 lt = ui_theme != nullptr ? MeasureUIText(c, h.label, size, *ui_theme)
                                            : c.Measure(h.label, size);
        const float label_x = x + cw + label_gap;
        if (label_x + lt.x > area.x1)
        {
            break;
        }
        if (draw)
        {
            DrawChipsView(c, {x, y}, size, chips, ui_theme);
            c.Note(ProbeKind::Value, "hint-key", {x, y, x + cw, y + row_h});
            DrawHintLabel(c, {label_x, y}, row_h, size, lt, label_col, h.label, ui_theme);
            c.Note(ProbeKind::Label, "hint-label", {label_x, y, label_x + lt.x, y + row_h});
        }
        x = label_x + lt.x + gap;
    }
    return {area.x0, y, std::max(area.x0, x - gap), y + row_h};
}

}
