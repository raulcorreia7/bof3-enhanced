#include "game/data_tables.h"
#include "game/mod_hook_table.h"
#include "game/native_runtime.h"

#include "mod/mod_api_v1.h"
#include "runtime/images.h"
#include "runtime/overlay_registry.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <source_location>
#include <vector>

namespace
{
void Check(bool ok, std::source_location where = std::source_location::current())
{
    if (!ok)
    {
        std::fprintf(stderr, "%s:%u failed\n", where.file_name(), where.line());
        std::exit(1);
    }
}

void TestDataTablesBindEveryAppliedRow()
{
    for (const ModTable& table : game::kModTables)
    {
        if (table.apply != MOD_APPLY_BOOT)
        {
            continue;
        }
        const DataTable* bound = DataTables_Find(table.row);
        Check(bound != nullptr);
        Check(bound == nullptr || bound->row == table.row);
    }
}

struct OneRow
{
    ModRowOverride row;
    std::uint16_t table;
};

std::uint32_t OneRowOf(void* context, std::uint16_t row, const ModRowOverride** out)
{
    const auto* one = static_cast<const OneRow*>(context);
    if (row != one->table)
    {
        return 0;
    }
    *out = &one->row;
    return 1;
}

void TestDataTableOverrideSurvivesResidentActivation()
{
    const ModTable& first = game::kModTables.front();
    const DataTable* table = DataTables_Find(first.row);
    Check(table != nullptr);
    if (table == nullptr)
    {
        return;
    }
    auto* base = static_cast<std::uint8_t*>(table->base);
    const std::vector<std::uint8_t> retail(base, base + table->size);
    std::vector<std::uint8_t> changed = retail;
    Check(changed.data() != nullptr && !changed.empty());
    if (changed.data() == nullptr || changed.empty())
    {
        return;
    }
    changed.front() ^= std::numeric_limits<std::uint8_t>::max();
    OneRow one{{changed.data(), 0, table->size}, first.row};
    const ModHost host{
        MOD_HOST_VERSION, sizeof(ModHost), &one,    nullptr, nullptr, nullptr, &OneRowOf, nullptr,
        nullptr,          nullptr,         nullptr, nullptr, nullptr, nullptr, nullptr,
    };
    Check(DataTables_Apply(&host, table) == 1);

    machine::OverlayRegistry overlays(game::NativeProgramImages());
    overlays.SetSlotHooks(game::NativeSlotHooks());
    for (const machine::ProgramImage& image : game::NativeProgramImages())
    {
        if (image.is_resident)
        {
            overlays.Activate(image, true);
        }
    }
    Check(std::memcmp(base, changed.data(), table->size) == 0);
    std::memcpy(base, retail.data(), table->size);
}

}

int main()
{
    TestDataTablesBindEveryAppliedRow();
    TestDataTableOverrideSurvivesResidentActivation();
    return 0;
}
