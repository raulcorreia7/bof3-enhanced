#pragma once

#include "features/mods/v1/records.h"

#ifdef __cplusplus
extern "C"
{
#endif
    void Bof3ModReset(void);
    int Bof3ModOriginal(int id, const int64_t* args);
    int Bof3ModLesson(int master, int skill);
    int Bof3ModLocked(int slot);
    void Bof3ModVictory(int* values);
    int Bof3ModView(const char* name, int index, ModRecord* out);
    int Bof3ModInventory(int category, int item, int count);
    int Bof3ModCommand(const char* action, int a, int b, int c, int d, int execute);
#ifdef __cplusplus
}
#endif
