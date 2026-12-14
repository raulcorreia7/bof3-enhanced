#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    typedef enum SymbolDbKind
    {
        SYMBOL_DB_DATA,
        SYMBOL_DB_FUNC,
    } SymbolDbKind;

    typedef enum SymbolDbSignature
    {
        SYMBOL_DB_SIG_NONE,
        SYMBOL_DB_SIG_SUPPORTED,
        SYMBOL_DB_SIG_NO_PROTOTYPE,
        SYMBOL_DB_SIG_AMBIGUOUS,
        SYMBOL_DB_SIG_VARIADIC,
        SYMBOL_DB_SIG_AGGREGATE,
        SYMBOL_DB_SIG_UNSUPPORTED_TYPE,
    } SymbolDbSignature;

    typedef struct SymbolDbField
    {
        const char* name;
        const char* type;
        uint32_t offset;
        uint32_t size;
    } SymbolDbField;

    typedef struct SymbolDbType
    {
        const char* name;
        uint32_t size;
        uint32_t first_field;
        uint32_t field_count;
    } SymbolDbType;

    typedef struct SymbolDbEntry
    {
        const char* name;
        const char* image;
        const char* type;
        const char* signature;
        uint32_t guest_addr;
        uint32_t guest_size;
        uint8_t kind;
        uint8_t sig_class;
        int32_t layout;
    } SymbolDbEntry;

    const SymbolDbEntry* SymbolDb_Find(const char* name, const char* image);
    const SymbolDbType* SymbolDb_Layout(const SymbolDbEntry* entry);
    const SymbolDbField* SymbolDb_Field(const SymbolDbType* type, const char* name);

#ifdef __cplusplus
}
#endif
