#include "title_menu.h"

#include "engine/input/pad/pad.h"
#include "engine/state/mode/mode.h"
#include "overlays/menu/start/08/start_08.h"
#include "sys/sched.h"

enum
{
    kCampMenuLoaded = 1,
    kShowCampChoice = 4,
    kPickCampChoice = 5,
    kLeaveCampChoice = 6,
    kContinueY = 120,
    kNewGameOnlyY = 104,
    kChoiceSpacing = 32,
    kChoicePageX = 896,
    kChoicePageY = 0,
    kChoiceClutX = 32,
    kChoiceClutRow = 3,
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

static Bof3TitleSettingsRow s_settings_row;
static uint32_t s_settings_rgba[kSettingsWidth * kSettingsHeight];
static bool s_settings_art_ready;

static struct TitleSettingsDrawState
{
    u8 shade;
    u8 drawn_step;
} s_draw;

static bool InChoiceMenu(void)
{
    return g_SysThreads[0].entry == Game_UpdateCampMenu && g_GameMode == kCampMenuLoaded &&
           g_GameEntrySubstate == MENU_CAMP_STEP_UPDATE_CHOICE;
}

static bool HasContinue(void)
{
    return D_801ED86C != 0;
}

static int LastChoiceY(void)
{
    return HasContinue() ? kContinueY : kNewGameOnlyY;
}

Bof3TitleMenu Bof3ReadTitleMenu(void)
{
    // The title thread hands off to this callback before showing New Game and Continue.
    // Its mode 1 runs the choice menu. The same overlay also handles save and name entry.
    const bool showing = g_MenuCampStep == kShowCampChoice;
    const bool ready =
        g_MenuCampStep == kPickCampChoice && (g_UIMessageState.flags & FRONTEND_FLAG_CONFIRM) != 0;
    if (!InChoiceMenu() || (!showing && !ready))
    {
        return (Bof3TitleMenu){0};
    }

    return (Bof3TitleMenu){
        .ready = ready,
        .last_choice_selected = !HasContinue() || D_801ED7EC == 0,
        .confirm_buttons = (uint16_t)(g_InputMasks[MENU_INPUT_CONFIRM] | PADstart),
        .cancel_buttons = g_InputMasks[MENU_INPUT_CANCEL],
        .next_choice_y = (float)(LastChoiceY() + kChoiceSpacing) / SCREEN_HEIGHT,
        .brightness = (float)MAX(s_draw.shade, kUnfocusedShade) / kFullChoiceShade,
        .opacity =
            showing ? (float)(HasContinue() ? D_801ED868 : D_801ED864) / kFullChoiceShade : 1.0F,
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
    return r8 | (g8 << 8U) | (b8 << 16U) | 0xFF000000U;
}

static void CaptureSettingsArt(void)
{
    static u32 page[kSettingsHeight][kNewGameSpan / kPixelsPerWord];
    static u32 clut_words[kClutColors / 2];
    uint32_t palette[kClutColors];
    RECT rect;
    bool has_pixel = false;
    int x = kSettingsInset;

    setRECT(&rect, kChoicePageX, kChoicePageY, kNewGameSpan / kBitsPerPixel, kSettingsHeight);
    StoreImage(&rect, &page[0][0]);
    setRECT(&rect, kChoiceClutX, STAGE_PALETTE_Y + kChoiceClutRow, kClutColors, 1);
    StoreImage(&rect, clut_words);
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

    for (int i = 0; i < (int)ARRAY_COUNT(kSettingsWord); ++i)
    {
        const TitleGlyph* glyph = &kSettingsWord[i];
        for (int y = 0; y < kSettingsHeight; ++y)
        {
            for (int column = 0; column < glyph->width; ++column)
            {
                const u32 index = glyph->drawn != NULL ? DrawnTexel(glyph->drawn[y][column])
                                                       : PageTexel(page[y], glyph->page_x + column);
                const uint32_t color = palette[index];
                if (color != 0U)
                {
                    s_settings_rgba[(size_t)y * (size_t)kSettingsWidth + (size_t)(x + column)] =
                        color;
                    has_pixel = true;
                }
            }
        }
        x += glyph->width + kGlyphGap;
    }
    s_settings_art_ready = has_pixel;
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
    const u8 step = s_draw.drawn_step;
    const bool shown = s_settings_row != BOF3_TITLE_SETTINGS_HIDDEN && in_menu;
    const bool lit = step == kPickCampChoice && s_settings_row == BOF3_TITLE_SETTINGS_LIT;

    s_draw.drawn_step = shown ? g_MenuCampStep : 0;
    s_settings_art_ready = s_settings_art_ready && in_menu;
    if (in_menu && !s_settings_art_ready && g_MenuCampStep >= kShowCampChoice &&
        g_MenuCampStep <= kLeaveCampChoice)
    {
        CaptureSettingsArt();
    }
    if (lit)
    {
        u8* game_choice = D_801ED7EC != 0 ? &D_801ED864 : &D_801ED868;
        *game_choice = (u8)MAX(*game_choice - 2 * kShadeStep, kUnfocusedShade);
    }
    if (!shown || step < kShowCampChoice || step > kLeaveCampChoice)
    {
        s_draw.shade = 0;
        return;
    }
    if (step != kLeaveCampChoice)
    {
        const int target = lit ? kFullChoiceShade : kUnfocusedShade;
        const int shade = s_draw.shade;
        s_draw.shade = (u8)(shade < target   ? MIN(shade + kShadeStep, target)
                            : shade > target ? MAX(shade - kShadeStep, target)
                                             : shade);
    }
}
