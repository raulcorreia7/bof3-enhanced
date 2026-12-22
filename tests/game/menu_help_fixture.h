#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    int MenuHelpSkillsTabCount(void);
    uint16_t MenuHelpSkillsTabMessageID(int tab);
    int MenuHelpPartyTabCount(void);
    uint16_t MenuHelpPartyTabMessageID(int tab);
    int MenuHelpItemsTabCount(void);
    uint16_t MenuHelpItemsTabMessageID(int tab);
    int MenuHelpEquipTabCount(void);
    uint16_t MenuHelpEquipTabMessageID(int tab);

#ifdef __cplusplus
}
#endif
