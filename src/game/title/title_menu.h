#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct Bof3TitleMenu
{
    bool ready;
    bool first_choice_selected;
    bool last_choice_selected;
    bool native_sprite_active;
    uint16_t confirm_buttons;
    uint16_t cancel_buttons;
    float next_choice_y;
    float opacity;
    float brightness;
} Bof3TitleMenu;

typedef enum Bof3TitleMenuAction
{
    BOF3_TITLE_MOVE,
    BOF3_TITLE_SELECT_FIRST,
    BOF3_TITLE_SELECT_LAST,
    BOF3_TITLE_CONFIRM,
    BOF3_TITLE_CANCEL,
} Bof3TitleMenuAction;

typedef enum Bof3TitleSettingsRow
{
    BOF3_TITLE_SETTINGS_HIDDEN,
    BOF3_TITLE_SETTINGS_IDLE,
    BOF3_TITLE_SETTINGS_LIT,
    BOF3_TITLE_SETTINGS_IDLE_LOCALIZED,
    BOF3_TITLE_SETTINGS_LIT_LOCALIZED,
} Bof3TitleSettingsRow;

enum
{
    BOF3_TITLE_SETTINGS_ART_W = 128,
    BOF3_TITLE_SETTINGS_ART_H = 16,
};

#ifdef __cplusplus
extern "C"
{
#endif
    Bof3TitleMenu Bof3ReadTitleMenu(void);
    bool Bof3ReadTitleSettingsArt(uint32_t* rgba, size_t count);
    void Bof3ApplyTitleMenuAction(Bof3TitleMenuAction action);
    void Bof3ShowTitleSettings(Bof3TitleSettingsRow row);
    void Bof3DrawTitleSettings(void);
    void* Bof3TitleSettingsState(size_t* size);
#ifdef __cplusplus
}
#endif
