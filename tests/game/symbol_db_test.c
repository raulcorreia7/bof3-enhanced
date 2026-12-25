#include "game/dev/symbol_db.h"

#include "battle/records.h"

#include <stddef.h>
#include <string.h>

int SymbolDbTest(void);

int SymbolDbTest(void)
{
    int failures = 0;
    const SymbolDbEntry* battle = SymbolDb_Find("g_Battle", NULL);
    failures += battle == NULL || battle->kind != SYMBOL_DB_DATA ||
                battle->guest_addr != 0x801462E0u || battle->guest_size != 0xFCu ||
                strcmp(battle->type, "BattleState") != 0 ||
                strcmp(battle->image, "exe/slus_004_22") != 0;

    const SymbolDbType* layout = SymbolDb_Layout(battle);
    const SymbolDbField* round = SymbolDb_Field(layout, "round");
    const SymbolDbField* action = SymbolDb_Field(layout, "action");
    failures += layout == NULL || layout->size != sizeof(BattleState);
    failures += round == NULL || round->offset != offsetof(BattleState, round) ||
                round->size != sizeof(u32);
    failures += action == NULL || action->offset != offsetof(BattleState, action) ||
                action->size != sizeof(void*);

    const SymbolDbEntry* exp = SymbolDb_Find("Battle_GivePartyExp", "emi/battle/battle/03");
    failures += exp == NULL || exp->kind != SYMBOL_DB_FUNC || exp->guest_addr != 0x801DD59Cu ||
                exp->sig_class != SYMBOL_DB_SIG_SUPPORTED ||
                strcmp(exp->signature, "s32(s32)") != 0;
    // PsyQ SDK routines are omitted from decomp headers, so they stay unprototyped.
    const SymbolDbEntry* unprototyped = SymbolDb_Find("ApplyMatrix", "exe/slus_004_22");
    failures += unprototyped == NULL || unprototyped->sig_class != SYMBOL_DB_SIG_NO_PROTOTYPE ||
                unprototyped->signature[0] != '\0';
    failures += SymbolDb_Field(layout, "no_such_field") != NULL ||
                SymbolDb_Find("no_such_symbol", NULL) != NULL;
    return failures;
}
