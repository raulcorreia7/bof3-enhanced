#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    int MenuHelpSkillsTabCount(void);
    uint16_t MenuHelpSkillsTabMessageId(int tab);
    int MenuHelpPartyTabCount(void);
    uint16_t MenuHelpPartyTabMessageId(int tab);
    int MenuHelpItemsTabCount(void);
    uint16_t MenuHelpItemsTabMessageId(int tab);
    int MenuHelpEquipTabCount(void);
    uint16_t MenuHelpEquipTabMessageId(int tab);

#ifdef __cplusplus
}
#endif
