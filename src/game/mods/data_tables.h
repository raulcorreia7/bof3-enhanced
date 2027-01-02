#pragma once

#include "mod/mod_api.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    typedef int (*DataRowCheck)(const void* row);

    typedef struct DataTable
    {
        void* base;
        DataRowCheck valid;
        uint32_t count;
        uint16_t row;
        uint16_t size;
    } DataTable;

    const DataTable* DataTables_Find(uint16_t row);
    void DataTables_Backup(const DataTable* table);
    void DataTables_BackupAll(void);
    const void* DataTables_OriginalRow(const DataTable* table, uint32_t index);
    int DataTables_RestoreRow(const DataTable* table, uint32_t index);
    int DataTables_Apply(const ModHost* host, const DataTable* table);
    void DataTables_Restore(const DataTable* table);
    void DataTables_RestoreAll(void);

#ifdef __cplusplus
}
#endif
