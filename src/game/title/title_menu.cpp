#include "title_menu.h"

extern "C"
{
#include "engine/input/pad/pad.h"
#include "engine/state/mode/mode.h"
#include "overlays/menu/start/08/start_08.h"
#include "sys/sched.h"
}

enum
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
    kSettingsWidth = BOF3_TITLE_SETTINGS_ART_W,
    kSettingsHeight = BOF3_TITLE_SETTINGS_ART_H,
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
};

typedef struct TitleGlyph
{
    const char* const* drawn;
    u8 page_x;
    u8 width;
} TitleGlyph;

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
    {kDrawnS, 0, 11}, {NULL, kNewGameE, 14}, {kDrawnT, 0, 15},      {kDrawnT, 0, 15},
    {kDrawnI, 0, 9},  {NULL, kNewGameN, 16}, {NULL, kNewGameG, 16}, {kDrawnS, 0, 11},
};

typedef struct TitleSettingsPrims
{
    DR_MODE halo_mode;
    SPRT halo_sprt;
    DR_MODE text_mode;
    SPRT text_sprt;
} TitleSettingsPrims;

static Bof3TitleSettingsRow s_settings_row;
static uint32_t s_settings_rgba[kSettingsWidth * kSettingsHeight];
static u32 s_vram_backup[kSettingsHeight][kSettingsWidth / kPixelsPerWord];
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
    return row == BOF3_TITLE_SETTINGS_IDLE || row == BOF3_TITLE_SETTINGS_LIT;
}

static bool IsLitRow(Bof3TitleSettingsRow row)
{
    return row == BOF3_TITLE_SETTINGS_LIT || row == BOF3_TITLE_SETTINGS_LIT_LOCALIZED;
}

static bool InChoiceMenu(void)
{
    return g_SysThreads[0].entry == Game_UpdateCampMenu && g_GameMode == kCampMenuLoaded &&
           g_GameEntrySubstate == MENU_CAMP_STEP_UPDATE_CHOICE;
}

static bool HasContinue(void)
{
    return g_TitleHasSaveFile != 0;
}

static int LastChoiceY(void)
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
        return (Bof3TitleMenu){0};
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
    return texel == '.' ? 0U : texel <= '9' ? (u32)(texel - '0') : (u32)(texel - 'A') + 10U;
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
    const uint32_t r5 = (uint32_t)(entry & 0x1FU);
    const uint32_t g5 = (uint32_t)((entry >> 5U) & 0x1FU);
    const uint32_t b5 = (uint32_t)((entry >> 10U) & 0x1FU);
    const uint32_t r8 = (r5 << 3U) | (r5 >> 2U);
    const uint32_t g8 = (g5 << 3U) | (g5 >> 2U);
    const uint32_t b8 = (b5 << 3U) | (b5 >> 2U);
    constexpr uint32_t kOpaqueAlphaMask = 0xFF000000U;
    return r8 | (g8 << 8U) | (b8 << 16U) | kOpaqueAlphaMask;
}

static void CaptureAndUploadSettingsArt(void)
{
    static u32 page[kSettingsHeight][kNewGameSpan / kPixelsPerWord];
    static u32 indexed[kSettingsHeight][kSettingsWidth / kPixelsPerWord];
    static u32 clut_words[kClutColors / 2];
    uint32_t palette[kClutColors];
    RECT rect;
    bool has_pixel = false;
    int x = kSettingsInset;

    setRECT(&rect, kChoicePageX, kChoicePageY, kNewGameSpan / kBitsPerPixel, kSettingsHeight);
    StoreImage(&rect, &page[0][0]);
    setRECT(&rect, kChoiceClutX, STAGE_PALETTE_Y + kChoiceClutRow, kClutColors, 1);
    StoreImage(&rect, clut_words);
    if (!s_vram_uploaded)
    {
        setRECT(&rect, kChoicePageX, kChoicePageY + kSettingsPageV, kSettingsWidth / kBitsPerPixel,
                kSettingsHeight);
        StoreImage(&rect, &s_vram_backup[0][0]);
    }
    DrawSync(0);

    palette[0] = 0U;
    for (int i = 1; i < kClutColors; ++i)
    {
        const u16 entry = (u16)((clut_words[i / 2] >> ((i % 2) * 16)) & 0xFFFFU);
        palette[i] = DecodeClutColor(entry);
    }

    for (size_t i = 0; i < (size_t)kSettingsWidth * (size_t)kSettingsHeight; ++i)
    {
        s_settings_rgba[i] = 0U;
    }
    for (int y = 0; y < kSettingsHeight; ++y)
    {
        for (int word = 0; word < kSettingsWidth / kPixelsPerWord; ++word)
        {
            indexed[y][word] = 0U;
        }
    }

    for (int i = 0; i < (int)ARRAY_COUNT(kSettingsWord); ++i)
    {
        const TitleGlyph* glyph = &kSettingsWord[i];
        for (int y = 0; y < kSettingsHeight; ++y)
        {
            for (int column = 0; column < glyph->width; ++column)
            {
                const int px = x + column;
                const u32 index = glyph->drawn != NULL ? DrawnTexel(glyph->drawn[y][column])
                                                       : PageTexel(page[y], glyph->page_x + column);
                if (index != 0U && px >= 0 && px < kSettingsWidth)
                {
                    indexed[y][px / kPixelsPerWord] |= (index & kTexelMask)
                                                       << ((px % kPixelsPerWord) * kBitsPerPixel);
                }
                const uint32_t color = palette[index];
                if (color != 0U && px >= 0 && px < kSettingsWidth)
                {
                    s_settings_rgba[(size_t)y * (size_t)kSettingsWidth + (size_t)px] = color;
                    has_pixel = true;
                }
            }
        }
        x += glyph->width + kGlyphGap;
    }
    s_settings_art_ready = has_pixel;
    if (has_pixel && !s_vram_uploaded)
    {
        setRECT(&rect, kChoicePageX, kChoicePageY + kSettingsPageV, kSettingsWidth / kBitsPerPixel,
                kSettingsHeight);
        LoadImage(&rect, &indexed[0][0]);
        DrawSync(0);
        s_vram_uploaded = true;
    }
}

static void RestoreSettingsVram(void)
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
    if (g_GfxCurrentBuffer == NULL)
    {
        return;
    }
    TitleSettingsPrims* prims = &s_prims[g_GfxBufferIndex & 1U];
    OT_TYPE* ot = &g_GfxCurrentBuffer->ot[GFX_LAYER_UI];
    const s16 top_y = (s16)(HasContinue() ? kSettingsContinueTopY : kSettingsNewGameOnlyTopY);
    const s32 add_tpage =
        GetTPage(TPAGE_DEPTH_4BIT, TPAGE_ABR_ADD, kChoicePageX, kChoicePageY) & HALF_MASK;

    SetDrawMode(&prims->text_mode, 0, 0, add_tpage, NULL);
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
        SetDrawMode(&prims->halo_mode, 0, 0, sub_tpage, NULL);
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
    if (rgba == NULL || count < total || !s_settings_art_ready || !InChoiceMenu())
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
    case BOF3_TITLE_MOVE:
        SND_SEPlay(EMI_SE_ID(SND_BANK_COMMON, 1));
        break;
    case BOF3_TITLE_SELECT_FIRST:
        if (HasContinue())
        {
            g_TitleChoiceCursor = 1;
        }
        SND_SEPlay(EMI_SE_ID(SND_BANK_COMMON, 1));
        break;
    case BOF3_TITLE_SELECT_LAST:
        if (HasContinue())
        {
            g_TitleChoiceCursor = 0;
        }
        SND_SEPlay(EMI_SE_ID(SND_BANK_COMMON, 1));
        break;
    case BOF3_TITLE_CONFIRM:
        SND_SEPlay(EMI_SE_ID(SND_BANK_COMMON, 5));
        break;
    case BOF3_TITLE_CANCEL:
        SND_SEPlay(EMI_SE_ID(SND_BANK_COMMON, 6));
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

void Bof3DrawTitleSettings(void)
{
    const bool in_menu = InChoiceMenu();
    if (!in_menu)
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

    const bool shown = s_settings_row != BOF3_TITLE_SETTINGS_HIDDEN;
    if (shown && (!s_settings_art_ready || (IsNativeRow(s_settings_row) && !s_vram_uploaded)))
    {
        CaptureAndUploadSettingsArt();
    }

    u8 blend = 0;
    u8 draw_shade = s_draw.shade;
    if (cur_step == kShowCampChoice && prev_step < kShowCampChoice)
    {
        blend = 1;
        draw_shade = 0;
        s_draw.shade = 0;
        s_draw.fade_out_step = 0;
    }
    else if (cur_step == kShowCampChoice ||
             (cur_step == kPickCampChoice && prev_step == kShowCampChoice))
    {
        blend = 1;
        draw_shade = s_draw.shade;
        s_draw.shade = (u8)MIN((int)s_draw.shade + kShadeStep, kUnfocusedShade);
        s_draw.fade_out_step = 0;
    }
    else if (cur_step == kPickCampChoice ||
             (cur_step == kLeaveCampChoice && prev_step == kPickCampChoice))
    {
        blend = 0;
        const bool lit = cur_step == kPickCampChoice && IsLitRow(s_settings_row);
        if (lit)
        {
            u8* game_choice = g_TitleChoiceCursor != 0 ? &g_TitleChoiceTopBrightness
                                                       : &g_TitleChoiceBottomBrightness;
            *game_choice = (u8)MAX(*game_choice - 2 * kShadeStep, kUnfocusedShade);
        }
        draw_shade = s_draw.shade;
        const int target = lit ? kFullChoiceShade : kUnfocusedShade;
        const int shade = s_draw.shade;
        s_draw.shade = (u8)(shade < target   ? MIN(shade + kShadeStep, target)
                            : shade > target ? MAX(shade - kShadeStep, target)
                                             : shade);
        s_draw.fade_out_step = 0;
    }
    else
    {
        blend = 0;
        draw_shade = s_draw.shade;
        s_draw.fade_out_step = (u8)MIN((int)s_draw.fade_out_step + 1, kFadeOutFrames);
    }

    if (shown && IsNativeRow(s_settings_row) && s_vram_uploaded)
    {
        SubmitNativeSettingsSprite(draw_shade, blend);
    }
}
