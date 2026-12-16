#include "menu_help_fixture.h"

#include "overlays/menu/start/08/start_08.h"

#include <string.h>

enum
{
    MENU_PARTY_TAB_COUNT = 3,
    MENU_PARTY_HELP_BASE_ID = 0x1F,
    MENU_ITEMS_TAB_COUNT = 4,
    MENU_EQUIP_TAB_COUNT = 4,
    MENU_PRIM_SCRATCH_BYTES = 4096,
};

static u8 s_prim_scratch[MENU_PRIM_SCRATCH_BYTES];

int MenuHelpSkillsTabCount(void)
{
    return SKILLS_COMMAND_COUNT;
}

uint16_t MenuHelpSkillsTabMessageId(int tab)
{
    memset(&g_PadStates[0], 0, sizeof(g_PadStates[0]));
    memset(&g_UIPanelTasks[MENU_START_PANEL_DESCRIPTION], 0,
           sizeof(g_UIPanelTasks[MENU_START_PANEL_DESCRIPTION]));
    g_GfxPrimCursor = s_prim_scratch;
    g_StartSkillsCommandCursor = (s8)tab;
    Menu_SkillsChooseCommand();
    return (uint16_t)g_UIPanelTasks[MENU_START_PANEL_DESCRIPTION].u.message.id;
}

int MenuHelpPartyTabCount(void)
{
    return MENU_PARTY_TAB_COUNT;
}

uint16_t MenuHelpPartyTabMessageId(int tab)
{
    return (uint16_t)(tab + MENU_PARTY_HELP_BASE_ID);
}

int MenuHelpItemsTabCount(void)
{
    return MENU_ITEMS_TAB_COUNT;
}

uint16_t MenuHelpItemsTabMessageId(int tab)
{
    return g_StartEquipCommandMessages[tab];
}

int MenuHelpEquipTabCount(void)
{
    return MENU_EQUIP_TAB_COUNT;
}

uint16_t MenuHelpEquipTabMessageId(int tab)
{
    return g_StartEquipTargetMessages[tab];
}
