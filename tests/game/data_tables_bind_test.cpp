#include "console/cdrom/disc_catalog.h"
#include "game/data_tables.h"
#include "game/field_assets.h"
#include "game/mod_hook_table.h"
#include "game/native_runtime.h"

#include "../suite.h"
#include "mod/mod_api.h"
#include "runtime/images.h"
#include "runtime/overlay_registry.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <source_location>
#include <string_view>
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
    for (const ModTable& table : bof3::kModTables)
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

void TestNativeFieldsAreBoundPerBoot()
{
    const DataTable* retail = nullptr;
    for (const auto& table : bof3::kModTables)
    {
        if (std::string_view(table.api) == "row.area_loads")
        {
            retail = DataTables_Find(table.row);
            break;
        }
    }
    Check(retail != nullptr && retail->count == bof3::kFieldAreas);

    // The native area 007 table has 17 exit rows. No retail bytes are needed to
    // verify its span and that the game clones just the patched native record.
    constexpr std::uint32_t kArea = 7;
    constexpr std::size_t kCount = 17;
    constexpr std::array<std::uint8_t, 1> kStream = {0xFF};
    constexpr std::array<std::uint8_t, kCount * bof3::kFieldExitBytes> kExits{};
    const psx::NativeAsset setup{kArea, kStream};
    const psx::NativeAsset exits{bof3::kFieldAreas + kArea, kExits};
    const auto* original = static_cast<const std::uint8_t*>(retail->base);
    const auto* current =
        static_cast<const std::uint8_t*>(bof3::BuildFieldTable(std::array{setup, exits}));
    Check(current != nullptr);
    for (std::size_t i = 0; i < retail->count; ++i)
    {
        const auto offset = i * retail->size;
        Check((std::memcmp(original + offset, current + offset, retail->size) != 0) ==
              (i == kArea));
    }
    const auto* reset = bof3::BuildFieldTable({});
    Check(reset != nullptr &&
          std::memcmp(original, reset, static_cast<std::size_t>(retail->count) * retail->size) ==
              0);
    Check(bof3::BuildFieldTable(std::array{setup, setup}) == nullptr);
    Check(bof3::BuildFieldTable(std::array{exits, exits}) == nullptr);
    Check(bof3::BuildFieldTable(std::array{psx::NativeAsset{exits.key, kStream}}) == nullptr);
    Check(bof3::BuildFieldTable(std::array{psx::NativeAsset{setup.key, kExits}}) == nullptr);
    Check(bof3::BuildFieldTable(std::array{psx::NativeAsset{bof3::kFieldAreas * 2, kStream}}) ==
          nullptr);
    Check(bof3::BuildFieldTable(std::array{psx::NativeAsset{}}) == nullptr);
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

ModHost MakeRowHost(OneRow& one) noexcept
{
    return ModHost{
        .magic = MOD_ABI_MAGIC,
        .version = MOD_HOST_VERSION,
        .min_abi_version = MOD_HOST_MIN_ABI_VERSION,
        .edition = MOD_EDITION_ENHANCED,
        .size = sizeof(ModHost),
        .context = &one,
        .filter = nullptr,
        .notify = nullptr,
        .reject = nullptr,
        .rows = &OneRowOf,
        .reject_rows = nullptr,
        .func_call = nullptr,
        .toggle = nullptr,
        .table_base = nullptr,
        .cap = nullptr,
        .overlay_dispatch = nullptr,
        .script_opcode = nullptr,
        .emi_load_entry = nullptr,
    };
}

void TestDataTableOverrideSurvivesResidentActivation()
{
    const ModTable& first = bof3::kModTables.front();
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
    const ModHost host = MakeRowHost(one);
    Check(DataTables_Apply(&host, table) == 1);

    runtime::OverlayRegistry overlays(bof3::NativeProgramImages());
    overlays.SetSlotHooks(bof3::NativeSlotHooks());
    for (const runtime::ProgramImage& image : bof3::NativeProgramImages())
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

namespace
{
int RunTest(int /*argc*/, char** /*argv*/)
{
    TestDataTablesBindEveryAppliedRow();
    TestDataTableOverrideSurvivesResidentActivation();
    TestNativeFieldsAreBoundPerBoot();
    return 0;
}

const test_suite::Entry kEntry{"data_tables_bind_test", RunTest};

} // namespace
