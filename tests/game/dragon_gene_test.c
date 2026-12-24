#include <battle/records.h>
#include <game/gene.h>
#include <menu/save_data.h>
#include <stdio.h>
#include <string.h>

extern PartyMember* g_BattleMessageSlot;
extern Callback g_BattleGeneLeftListModeHandlers[7];
void Battle_EnterDragonForm__emi_battle_battle_15(void);

enum
{
    kApplyHistoryRow = 5,
    kDragonFlags = BATTLER_ACTION_DRAGON_FORM | BATTLER_ACTION_DRAGON_FORM_CONTROLLED |
                   BATTLER_ACTION_DRAGON_FORM_BERSERK,
};

struct GeneCase
{
    const char* name;
    BattleSlot selected;
    u8 count;
    u8 cost;
    DragonForm form;
    u32 flags;
};

static int CheckAccession(const struct GeneCase* test)
{
    memset(&g_Battle, 0, sizeof(g_Battle));
    memset(&g_Game.members[0], 0, sizeof(g_Game.members[0]));
    memset(&g_SaveData.characters[0], 0, sizeof(g_SaveData.characters[0]));
    g_Battle.party_count = 1;
    g_Battle.living_party_count = 1;
    g_Battle.gene_ap_cost = 0xff;
    g_BattleMessageSlot = &g_Game.members[0];
    g_BattleTargetCursorCol = 0;
    g_BattleGeneRowBase = 0;
    g_BattleTargetRows[0] = test->selected;

    // Apply the saved selection through the original Accession history handler.
    g_BattleGeneLeftListModeHandlers[kApplyHistoryRow]();
    if (g_Battle.gene_count != test->count || g_Battle.gene_ap_cost != test->cost)
    {
        fprintf(stderr, "%s: selected %u genes at %u AP, expected %u genes at %u AP\n", test->name,
                (unsigned)g_Battle.gene_count, (unsigned)g_Battle.gene_ap_cost,
                (unsigned)test->count, (unsigned)test->cost);
        return 1;
    }

    Battle_EnterDragonForm__emi_battle_battle_15();
    const u32 flags = g_Game.members[0].u.turn.action_flags.value & kDragonFlags;
    if (g_Battle.dragon_form != test->form || flags != test->flags)
    {
        fprintf(stderr, "%s: form %u, flags %#x, expected form %u, flags %#x\n", test->name,
                (unsigned)g_Battle.dragon_form, (unsigned)flags, (unsigned)test->form,
                (unsigned)test->flags);
        return 1;
    }
    return 0;
}

int run_dragon_gene_test(void)
{
    const u32 transformed = BATTLER_ACTION_DRAGON_FORM;
    const u32 controlled = transformed | BATTLER_ACTION_DRAGON_FORM_CONTROLLED;
    const u32 berserk = transformed | BATTLER_ACTION_DRAGON_FORM_BERSERK;
    const struct GeneCase cases[] = {
        {"Trygon",
         {GENE_FLAME, GENE_FROST, GENE_THUNDER, DRAGON_FORM_TRYGON},
         3,
         15,
         DRAGON_FORM_TRYGON,
         transformed},
        {"True Kaiser",
         {GENE_INFINITY, GENE_TRANCE, GENE_RADIANCE, DRAGON_FORM_TRUE_KAISER},
         3,
         53,
         DRAGON_FORM_TRUE_KAISER,
         controlled},
        {"True Kaiser reordered",
         {GENE_RADIANCE, GENE_INFINITY, GENE_TRANCE, DRAGON_FORM_TRUE_KAISER},
         3,
         53,
         DRAGON_FORM_TRUE_KAISER,
         controlled},
        {"Failure Kaiser",
         {GENE_INFINITY, GENE_FAILURE, GENE_EMPTY, DRAGON_FORM_FAILURE_KAISER},
         2,
         41,
         DRAGON_FORM_FAILURE_KAISER,
         controlled},
        {"Berserk Kaiser",
         {GENE_INFINITY, GENE_EMPTY, GENE_EMPTY, DRAGON_FORM_BERSERK_KAISER},
         1,
         40,
         DRAGON_FORM_BERSERK_KAISER,
         berserk},
        {"Failure whelp",
         {GENE_FAILURE, GENE_EMPTY, GENE_EMPTY, DRAGON_FORM_WHELP},
         1,
         1,
         DRAGON_FORM_WHELP,
         transformed},
    };
    int failed = 0;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i)
    {
        failed |= CheckAccession(&cases[i]);
    }
    return failed;
}
