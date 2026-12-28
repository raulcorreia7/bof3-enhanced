#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    enum
    {
        MOD_MAX_FIELDS = 48
    };

    typedef struct ModField
    {
        const char* name;
        void* address;
        int64_t minimum;
        int64_t maximum;
        uint8_t width;
    } ModField;

    typedef struct ModRecord
    {
        ModField fields[MOD_MAX_FIELDS];
        unsigned count;
        const char* capability;
        void* row;
        uint16_t size;
        int (*valid)(const void*);
    } ModRecord;

    typedef struct ModRecords
    {
        int (*view)(const char* name, int index, ModRecord* out);
        int (*inventory)(int category, int item, int count);
        int (*command)(const char* action, int a, int b, int c, int d, int execute);
        uint32_t (*symbol)(const char* name);
        uint8_t* (*memory)(uint32_t address, uint32_t size);
        int (*table_info)(const char* name, int* out_count, int* out_row_size);
        uint32_t (*symbol_at)(int index, const char** out_name);
        uint8_t* (*memory_ex)(uint32_t address, uint32_t size, int full_ram);
    } ModRecords;

#ifdef __cplusplus
}
#endif
