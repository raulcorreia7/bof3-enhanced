#include "game/dev/symbol_db.h"

#include <algorithm>
#include <cstddef>
#include <span>
#include <string_view>
#include <utility>

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    extern const SymbolDbEntry g_SymbolDbEntries[];
    extern const std::size_t g_SymbolDbEntryCount;
    extern const SymbolDbType g_SymbolDbTypes[];
    extern const std::size_t g_SymbolDbTypeCount;
    extern const SymbolDbField g_SymbolDbFields[];
}

// NOLINTEND(readability-identifier-naming)

extern "C" const SymbolDbEntry* SymbolDb_Find(const char* name, const char* image)
{
    const std::span entries(g_SymbolDbEntries, g_SymbolDbEntryCount);
    const std::string_view key = name;
    auto it = std::ranges::lower_bound(entries, key, {}, [](const SymbolDbEntry& e)
                                       { return std::string_view(e.name); });
    for (; it != entries.end() && key == it->name; ++it)
    {
        if (image == nullptr || std::string_view(image) == it->image)
        {
            return &*it;
        }
    }
    return nullptr;
}

extern "C" const SymbolDbType* SymbolDb_Layout(const SymbolDbEntry* entry)
{
    if (entry == nullptr || entry->layout < 0 ||
        std::cmp_greater_equal(entry->layout, g_SymbolDbTypeCount))
    {
        return nullptr;
    }
    return &g_SymbolDbTypes[entry->layout];
}

extern "C" const SymbolDbField* SymbolDb_Field(const SymbolDbType* type, const char* name)
{
    if (type == nullptr)
    {
        return nullptr;
    }
    const std::span fields(g_SymbolDbFields + type->first_field, type->field_count);
    const auto it = std::ranges::find(fields, std::string_view(name), [](const SymbolDbField& f)
                                      { return std::string_view(f.name); });
    return it == fields.end() ? nullptr : &*it;
}
