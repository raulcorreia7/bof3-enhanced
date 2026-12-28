#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif
    typedef struct ModRecord ModRecord;
    void ModReset(void);
    int ModOriginal(int id, const int64_t* args);
    int ModLesson(int master, int skill);
    int ModLocked(int slot);
    void ModVictory(int* values);
    int ModView(const char* name, int index, ModRecord* out);
    const char* ModCanonicalTableName(const char* name);
    int ModInventory(int category, int item, int count);
    int ModCommand(const char* action, int a, int b, int c, int d, int execute);
    int ModNamedGlobalAt(int index, const char** out_name, void** out_ptr, size_t* out_size);
#ifdef __cplusplus
}
#endif
