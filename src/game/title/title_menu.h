#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct TitleMenuState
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
} TitleMenuState;

typedef enum TitleMenuInput
{
    TITLE_MOVE,
    TITLE_SELECT_FIRST,
    TITLE_SELECT_LAST,
    TITLE_CONFIRM,
    TITLE_CANCEL,
} TitleMenuInput;

typedef enum TitleSettingsRowState
{
    TITLE_SETTINGS_HIDDEN,
    TITLE_SETTINGS_IDLE,
    TITLE_SETTINGS_LIT,
    TITLE_SETTINGS_IDLE_LOCALIZED,
    TITLE_SETTINGS_LIT_LOCALIZED,
} TitleSettingsRowState;

enum
{
    TITLE_SETTINGS_ART_W = 128,
    TITLE_SETTINGS_ART_H = 16,
};

#ifdef __cplusplus
extern "C"
{
#endif
    TitleMenuState TitleMenuRead(void);
    bool TitleMenuReadSettingsArt(uint32_t* rgba, size_t count);
    void TitleMenuApplyAction(TitleMenuInput action);
    void TitleMenuShowSettings(TitleSettingsRowState row);
    void TitleMenuDrawSettings(void);
    void* TitleMenuSettingsState(size_t* size);
#ifdef __cplusplus
}
#endif
