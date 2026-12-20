#include "title_menu.h"

#include "game/port.h"

#include <cstddef>
#include <cstdint>
#include <libetc.h>
#include <libgpu.h>
#include <platform/native/types.h>

extern "C"
{
#include "audio/se.h"
#include "common/util.h"
#include "engine/input/pad/pad.h"
#include "engine/state/mode/mode.h"
#include "gfx/prim.h"
#include "gfx/vram.h"
#include "match/bss_aliases.h"
// gameui.h defines SND_VOICE_COUNT as a macro, which breaks the audio/audio.h
// enum reached through start_08.h; keep start_08.h first.
// clang-format off
#include "overlays/menu/start/08/start_08.h"
#include "menu/gameui.h"
// clang-format on
#include "slus/exports.h"
#include "sys/sched.h"
}

enum : std::uint16_t
{
    kCampMenuLoaded = 1,
    kShowCampChoice = 4,
    kPickCampChoice = 5,
    kLeaveCampChoice = 6,
    kContinueY = 120,
    kNewGameOnlyY = 104,
    kSettingsContinueTopY = 144,
    kSettingsNewGameOnlyTopY = 128,
    kSettingsX = 96,
    kChoiceSpacing = 32,
    kChoicePageX = 896,
    kChoicePageY = 0,
    kSettingsPageV = 32,
    kChoiceClutX = 32,
    kChoiceClutRow = 3,
    kHaloClutX = 0,
    kHaloClutRow = 11,
    kClutColors = 16,
    kClutWordShift = 16,
    kWordMask = 0xFFFFU,
    kSettingsWidth = TITLE_SETTINGS_ART_W,
    kSettingsHeight = TITLE_SETTINGS_ART_H,
    kSettingsInset = 3,
    kGlyphGap = 2,
    kNewGameN = 1,
    kNewGameE = 19,
    kNewGameG = 64,
    kNewGameSpan = 96,
    kPixelsPerWord = 8,
    kBitsPerPixel = 4,
    kTexelMask = 0xF,
    kShadeStep = 8,
    kUnfocusedShade = 0x40,
    kFullChoiceShade = 0x80,
    kFadeOutFrames = 16,
    kAlphaDigitOffset = 10,
    kRgbMask = 0x1FU,
    kRgbShiftG = 5U,
    kRgbShiftB = 10U,
    kRgbExpandUp = 3U,
    kRgbExpandDown = 2U,
    kGreenByteShift = 8U,
    kBlueByteShift = 16U,
};

constexpr uint32_t kOpaqueAlphaMask = 0xFF000000U;

struct TitleGlyph
{
    const char* const* drawn;
    int page_x;
    int width;
};

// clang-format off
static const char* const kDrawnS[kSettingsHeight] = {
    "..4211124F.",
    ".411331115F",
    ".114FFF215F",
    ".114F..F14F",
    ".CCCF...D9F",
    ".7666AF.FFF",
    ".F66667F...",
    "..F8DDDDBF.",
    "...FADDDDF.",
    "....FF7778F",
    "99F...F777F",
    "97F....877F",
    "A78F...779F",
    "B777AA877FF",
    "F9877789FF.",
    ".FFFFFFFF..",
};

static const char* const kDrawnT[kSettingsHeight] = {
    "22111111111122F",
    "334F5311FFF433F",
    "4FFFF411F..FF4F",
    "FF...911F....FF",
    ".....9CCF......",
    ".....966F......",
    ".....966F......",
    ".....966F......",
    ".....9DDF......",
    ".....9DDF......",
    ".....977F......",
    ".....977F......",
    ".....9779F.....",
    "....A8778AF....",
    "...97777779F...",
    "...FFFFFFFFF...",
};

static const char* const kDrawnI[kSettingsHeight] = {
    ".433334F.",
    ".F3114FF.",
    "..411FF..",
    "..911F...",
    "..9CCF...",
    "..966F...",
    "..966F...",
    "..966F...",
    "..9DDF...",
    "..9DDF...",
    "..977F...",
    "..977F...",
    "..9779F..",
    ".A8778AF.",
    "97777779F",
    "FFFFFFFFF",
};
// clang-format on

static const TitleGlyph kSettingsWord[] = {
    {kDrawnS, 0, 11}, {nullptr, kNewGameE, 14}, {kDrawnT, 0, 15},         {kDrawnT, 0, 15},
    {kDrawnI, 0, 9},  {nullptr, kNewGameN, 16}, {nullptr, kNewGameG, 16}, {kDrawnS, 0, 11},
};

struct TitleSettingsPrims
{
    DR_MODE halo_mode;
    SPRT halo_sprt;
    DR_MODE text_mode;
    SPRT text_sprt;
};

static Bof3TitleSettingsRow s_settings_row;
static uint32_t s_settings_rgba[kSettingsWidth * kSettingsHeight];
static u32 s_vram_backup[kSettingsHeight][kSettingsWidth / kPixelsPerWord];
static u32 s_page[kSettingsHeight][kNewGameSpan / kPixelsPerWord];
static u32 s_indexed[kSettingsHeight][kSettingsWidth / kPixelsPerWord];
static u32 s_clut_words[kClutColors / 2];
static TitleSettingsPrims s_prims[2];
static bool s_settings_art_ready;
static bool s_vram_uploaded;

static struct TitleSettingsDrawState
{
    u8 shade;
    u8 prev_step;
    u8 fade_out_step;
} s_draw;

static bool IsNativeRow(Bof3TitleSettingsRow row)
{
    return row == TITLE_SETTINGS_IDLE || row == TITLE_SETTINGS_LIT;
}

static bool IsLitRow(Bof3TitleSettingsRow row)
{
    return row == TITLE_SETTINGS_LIT || row == TITLE_SETTINGS_LIT_LOCALIZED;
}

static bool InChoiceMenu()
{
    return g_SysThreads[0].entry == Game_UpdateCampMenu && g_GameMode == kCampMenuLoaded &&
           g_GameEntrySubstate == MENU_CAMP_STEP_UPDATE_CHOICE;
}

static bool HasContinue()
{
    return g_TitleHasSaveFile != 0;
}

static int LastChoiceY()
{
    return HasContinue() ? kContinueY : kNewGameOnlyY;
}

Bof3TitleMenu Bof3ReadTitleMenu(void)
{
    const bool showing = g_MenuCampStep == kShowCampChoice;
    const bool picking = g_MenuCampStep == kPickCampChoice;
    const bool leaving = g_MenuCampStep == kLeaveCampChoice;
    const bool ready = picking && (g_UIMessageState.flags & FRONTEND_FLAG_CONFIRM) != 0;
    if (!InChoiceMenu() || (!showing && !picking && !leaving))
    {
        return {};
    }

    float opacity = 1.0F;
    if (showing)
    {
        opacity = (float)s_draw.shade / (float)kUnfocusedShade;
    }
    else if (leaving)
    {
        const int remaining = MAX(kFadeOutFrames - (int)s_draw.fade_out_step, 0);
        opacity = (float)remaining / (float)kFadeOutFrames;
    }

    return (Bof3TitleMenu){
        .ready = ready,
        .first_choice_selected = !HasContinue() || g_TitleChoiceCursor != 0,
        .last_choice_selected = !HasContinue() || g_TitleChoiceCursor == 0,
        .native_sprite_active = IsNativeRow(s_settings_row) && s_vram_uploaded,
        .confirm_buttons = (uint16_t)(g_InputMasks[MENU_INPUT_CONFIRM] | PADstart),
        .cancel_buttons = g_InputMasks[MENU_INPUT_CANCEL],
        .next_choice_y = (float)(LastChoiceY() + kChoiceSpacing) / SCREEN_HEIGHT,
        .opacity = opacity,
        .brightness = (float)s_draw.shade / (float)kFullChoiceShade,
    };
}

static u32 DrawnTexel(char texel)
{
    if (texel == '.')
    {
        return 0U;
    }
    if (texel <= '9')
    {
        return static_cast<u32>(texel - '0');
    }
    return static_cast<u32>(texel - 'A') + kAlphaDigitOffset;
}

static u32 PageTexel(const u32* row, int x)
{
    return (row[x / kPixelsPerWord] >> ((x % kPixelsPerWord) * kBitsPerPixel)) & kTexelMask;
}

static uint32_t DecodeClutColor(u16 entry)
{
    if (entry == 0U)
    {
        return 0U;
    }
    const auto r5 = static_cast<uint32_t>(entry & kRgbMask);
    const auto g5 = static_cast<uint32_t>((entry >> kRgbShiftG) & kRgbMask);
    const auto b5 = static_cast<uint32_t>((entry >> kRgbShiftB) & kRgbMask);
    const uint32_t r8 = (r5 << kRgbExpandUp) | (r5 >> kRgbExpandDown);
    const uint32_t g8 = (g5 << kRgbExpandUp) | (g5 >> kRgbExpandDown);
    const uint32_t b8 = (b5 << kRgbExpandUp) | (b5 >> kRgbExpandDown);
    return r8 | (g8 << kGreenByteShift) | (b8 << kBlueByteShift) | kOpaqueAlphaMask;
}

static void CaptureSettingsVram()
{
    RECT rect;
    setRECT(&rect, kChoicePageX, kChoicePageY, kNewGameSpan / kBitsPerPixel, kSettingsHeight);
    StoreImage(&rect, &s_page[0][0]);
    setRECT(&rect, kChoiceClutX, STAGE_PALETTE_Y + kChoiceClutRow, kClutColors, 1);
    StoreImage(&rect, s_clut_words);
    if (!s_vram_uploaded)
    {
        setRECT(&rect, kChoicePageX, kChoicePageY + kSettingsPageV, kSettingsWidth / kBitsPerPixel,
                kSettingsHeight);
        StoreImage(&rect, &s_vram_backup[0][0]);
    }
    DrawSync(0);
}

static void DecodeSettingsPalette(uint32_t* palette)
{
    palette[0] = 0U;
    for (int i = 1; i < kClutColors; ++i)
    {
        const auto entry =
            static_cast<u16>((s_clut_words[i / 2] >> ((i % 2) * kClutWordShift)) & kWordMask);
        palette[i] = DecodeClutColor(entry);
    }
}

static void ClearSettingsBuffers()
{
    for (u32& pixel : s_settings_rgba)
    {
        pixel = 0U;
    }
    for (auto& row : s_indexed)
    {
        for (u32& word : row)
        {
            word = 0U;
        }
    }
}

static bool InSettingsArtBounds(int x)
{
    return x >= 0 && x < kSettingsWidth;
}

static u32 GlyphTexel(const TitleGlyph& glyph, int y, int column)
{
    if (glyph.drawn != nullptr)
    {
        return DrawnTexel(glyph.drawn[y][column]);
    }
    return PageTexel(s_page[y], glyph.page_x + column);
}

static void StoreIndexedTexel(int y, int px, u32 index)
{
    if (index == 0U)
    {
        return;
    }
    s_indexed[y][px / kPixelsPerWord] |= (index & kTexelMask)
                                         << ((px % kPixelsPerWord) * kBitsPerPixel);
}

static bool StoreRgbaTexel(int y, int px, uint32_t color)
{
    if (color == 0U)
    {
        return false;
    }
    const auto row = static_cast<std::size_t>(y);
    const auto column = static_cast<std::size_t>(px);
    s_settings_rgba[(row * static_cast<std::size_t>(kSettingsWidth)) + column] = color;
    return true;
}

static bool CompositeGlyph(const uint32_t* palette, const TitleGlyph& glyph, int x)
{
    bool has_pixel = false;
    for (int y = 0; y < kSettingsHeight; ++y)
    {
        for (int column = 0; column < glyph.width; ++column)
        {
            const int px = x + column;
            if (!InSettingsArtBounds(px))
            {
                continue;
            }
            const u32 index = GlyphTexel(glyph, y, column);
            StoreIndexedTexel(y, px, index);
            if (StoreRgbaTexel(y, px, palette[index]))
            {
                has_pixel = true;
            }
        }
    }
    return has_pixel;
}

static bool CompositeSettingsArt(const uint32_t* palette)
{
    bool has_pixel = false;
    int x = kSettingsInset;
    for (const TitleGlyph& glyph : kSettingsWord)
    {
        if (CompositeGlyph(palette, glyph, x))
        {
            has_pixel = true;
        }
        x += glyph.width + kGlyphGap;
    }
    return has_pixel;
}

static void UploadSettingsArt()
{
    if (!s_settings_art_ready || s_vram_uploaded)
    {
        return;
    }
    RECT rect;
    setRECT(&rect, kChoicePageX, kChoicePageY + kSettingsPageV, kSettingsWidth / kBitsPerPixel,
            kSettingsHeight);
    LoadImage(&rect, &s_indexed[0][0]);
    DrawSync(0);
    s_vram_uploaded = true;
}

static void CaptureAndUploadSettingsArt()
{
    uint32_t palette[kClutColors];
    CaptureSettingsVram();
    DecodeSettingsPalette(palette);
    ClearSettingsBuffers();
    s_settings_art_ready = CompositeSettingsArt(palette);
    UploadSettingsArt();
}

static void RestoreSettingsVram()
{
    if (!s_vram_uploaded)
    {
        return;
    }
    RECT rect;
    setRECT(&rect, kChoicePageX, kChoicePageY + kSettingsPageV, kSettingsWidth / kBitsPerPixel,
            kSettingsHeight);
    LoadImage(&rect, &s_vram_backup[0][0]);
    DrawSync(0);
    s_vram_uploaded = false;
}

static void SubmitNativeSettingsSprite(u8 shade, u8 blend)
{
    if (g_GfxCurrentBuffer == nullptr)
    {
        return;
    }
    TitleSettingsPrims* prims = &s_prims[g_GfxBufferIndex & 1U];
    OT_TYPE* ot = &g_GfxCurrentBuffer->ot[GFX_LAYER_UI];
    const s16 top_y = (s16)(HasContinue() ? kSettingsContinueTopY : kSettingsNewGameOnlyTopY);
    const s32 add_tpage =
        GetTPage(TPAGE_DEPTH_4BIT, TPAGE_ABR_ADD, kChoicePageX, kChoicePageY) & HALF_MASK;

    SetDrawMode(&prims->text_mode, 0, 0, add_tpage, nullptr);
    SetSprt(&prims->text_sprt);
    setXY0(&prims->text_sprt, kSettingsX, top_y);
    setUV0(&prims->text_sprt, 0, kSettingsPageV);
    setWH(&prims->text_sprt, kSettingsWidth, kSettingsHeight);
    setClut(&prims->text_sprt, kChoiceClutX, STAGE_PALETTE_Y + kChoiceClutRow);
    setRGB0(&prims->text_sprt, shade, shade, shade);
    SetSemiTrans(&prims->text_sprt, blend);
    AddPrim(ot, &prims->text_sprt);
    AddPrim(ot, &prims->text_mode);

    if (blend != 0)
    {
        const s32 sub_tpage =
            GetTPage(TPAGE_DEPTH_4BIT, TPAGE_ABR_SUB, kChoicePageX, kChoicePageY) & HALF_MASK;
        const u8 halo_shade = (u8)MIN((int)shade * 2, 0xFF);
        SetDrawMode(&prims->halo_mode, 0, 0, sub_tpage, nullptr);
        SetSprt(&prims->halo_sprt);
        setXY0(&prims->halo_sprt, kSettingsX, top_y);
        setUV0(&prims->halo_sprt, 0, kSettingsPageV);
        setWH(&prims->halo_sprt, kSettingsWidth, kSettingsHeight);
        setClut(&prims->halo_sprt, kHaloClutX, STAGE_PALETTE_Y + kHaloClutRow);
        setRGB0(&prims->halo_sprt, halo_shade, halo_shade, halo_shade);
        SetSemiTrans(&prims->halo_sprt, 1);
        AddPrim(ot, &prims->halo_sprt);
        AddPrim(ot, &prims->halo_mode);
    }
}

bool Bof3ReadTitleSettingsArt(uint32_t* rgba, size_t count)
{
    const size_t total = (size_t)kSettingsWidth * (size_t)kSettingsHeight;
    if (rgba == nullptr || count < total || !s_settings_art_ready || !InChoiceMenu())
    {
        return false;
    }
    for (size_t i = 0; i < total; ++i)
    {
        rgba[i] = s_settings_rgba[i];
    }
    return true;
}

void Bof3ApplyTitleMenuAction(Bof3TitleMenuAction action)
{
    if (!Bof3ReadTitleMenu().ready)
    {
        return;
    }

    switch (action)
    {
    case TITLE_MOVE:
        SND_SEPlay(EMI_SE_ID(SND_BANK_COMMON, 1)); // NOLINT(misc-include-cleaner)
        break;
    case TITLE_SELECT_FIRST:
        if (HasContinue())
        {
            g_TitleChoiceCursor = 1;
        }
        SND_SEPlay(EMI_SE_ID(SND_BANK_COMMON, 1)); // NOLINT(misc-include-cleaner)
        break;
    case TITLE_SELECT_LAST:
        if (HasContinue())
        {
            g_TitleChoiceCursor = 0;
        }
        SND_SEPlay(EMI_SE_ID(SND_BANK_COMMON, 1)); // NOLINT(misc-include-cleaner)
        break;
    case TITLE_CONFIRM:
        SND_SEPlay(EMI_SE_ID(SND_BANK_COMMON, 5)); // NOLINT(misc-include-cleaner)
        break;
    case TITLE_CANCEL:
        SND_SEPlay(EMI_SE_ID(SND_BANK_COMMON, 6)); // NOLINT(misc-include-cleaner)
        break;
    }
}

void* Bof3TitleSettingsState(size_t* size)
{
    *size = sizeof(s_draw);
    return &s_draw;
}

void Bof3ShowTitleSettings(Bof3TitleSettingsRow row)
{
    s_settings_row = row;
}

struct TitleSettingsFrame
{
    u8 shade;
    u8 blend;
};

static bool ShouldCaptureSettingsArt(bool shown)
{
    return shown && (!s_settings_art_ready || (IsNativeRow(s_settings_row) && !s_vram_uploaded));
}

static bool ShouldSubmitNativeSprite(bool shown)
{
    return shown && IsNativeRow(s_settings_row) && s_vram_uploaded;
}

static TitleSettingsFrame BeginChoiceFrame()
{
    s_draw.shade = 0;
    s_draw.fade_out_step = 0;
    return {.shade = 0, .blend = 1};
}

static TitleSettingsFrame ShowChoiceFrame()
{
    const TitleSettingsFrame frame = {.shade = s_draw.shade, .blend = 1};
    s_draw.shade = (u8)MIN((int)s_draw.shade + kShadeStep, kUnfocusedShade);
    s_draw.fade_out_step = 0;
    return frame;
}

static void DimSelectedChoice()
{
    u8* game_choice =
        g_TitleChoiceCursor != 0 ? &g_TitleChoiceTopBrightness : &g_TitleChoiceBottomBrightness;
    *game_choice = (u8)MAX(*game_choice - (2 * kShadeStep), kUnfocusedShade);
}

static u8 StepShadeToward(int shade, int target)
{
    if (shade < target)
    {
        return (u8)MIN(shade + kShadeStep, target);
    }
    if (shade > target)
    {
        return (u8)MAX(shade - kShadeStep, target);
    }
    return (u8)shade;
}

static TitleSettingsFrame PickChoiceFrame(u8 cur_step)
{
    const bool lit = cur_step == kPickCampChoice && IsLitRow(s_settings_row);
    if (lit)
    {
        DimSelectedChoice();
    }
    const TitleSettingsFrame frame = {.shade = s_draw.shade, .blend = 0};
    const int target = lit ? kFullChoiceShade : kUnfocusedShade;
    s_draw.shade = StepShadeToward(s_draw.shade, target);
    s_draw.fade_out_step = 0;
    return frame;
}

static TitleSettingsFrame FadeOutFrame()
{
    const TitleSettingsFrame frame = {.shade = s_draw.shade, .blend = 0};
    s_draw.fade_out_step = (u8)MIN((int)s_draw.fade_out_step + 1, kFadeOutFrames);
    return frame;
}

static TitleSettingsFrame AdvanceTitleSettings(u8 cur_step, u8 prev_step)
{
    if (cur_step == kShowCampChoice && prev_step < kShowCampChoice)
    {
        return BeginChoiceFrame();
    }
    if (cur_step == kShowCampChoice ||
        (cur_step == kPickCampChoice && prev_step == kShowCampChoice))
    {
        return ShowChoiceFrame();
    }
    if (cur_step == kPickCampChoice ||
        (cur_step == kLeaveCampChoice && prev_step == kPickCampChoice))
    {
        return PickChoiceFrame(cur_step);
    }
    return FadeOutFrame();
}

void Bof3DrawTitleSettings()
{
    if (!InChoiceMenu())
    {
        RestoreSettingsVram();
        s_settings_art_ready = false;
        s_draw.shade = 0;
        s_draw.prev_step = 0;
        s_draw.fade_out_step = 0;
        return;
    }

    const u8 cur_step = g_MenuCampStep;
    const u8 prev_step = s_draw.prev_step;
    s_draw.prev_step = cur_step;

    if (cur_step < kShowCampChoice || cur_step > kLeaveCampChoice)
    {
        s_draw.shade = 0;
        s_draw.fade_out_step = 0;
        return;
    }

    const bool shown = s_settings_row != TITLE_SETTINGS_HIDDEN;
    if (ShouldCaptureSettingsArt(shown))
    {
        CaptureAndUploadSettingsArt();
    }

    const TitleSettingsFrame frame = AdvanceTitleSettings(cur_step, prev_step);
    if (ShouldSubmitNativeSprite(shown))
    {
        SubmitNativeSettingsSprite(frame.shade, frame.blend);
    }
}
