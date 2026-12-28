#include "compat/psx/cdrom/disc_catalog.h"
#include "games/bof3/field/field_assets.h"
#include "games/bof3/mod_hook_table.h"
#include "games/bof3/mods/data_tables.h"
#include "games/bof3/native_runtime.h"
#include "mod/mod_api.h"
#include "sdk/runtime/images.h"
#include "sdk/runtime/overlay_registry.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <doctest.h>
#include <limits>
#include <string_view>
#include <vector>

namespace
{
void TestDataTablesBindEveryAppliedRow()
{
    for (const ModTable& table : bof3::kModTables)
    {
        if (table.apply != MOD_APPLY_BOOT)
        {
            continue;
        }
        const DataTable* bound = DataTables_Find(table.row);
        CHECK(bound != nullptr);
        if (bound == nullptr)
        {
            return;
        }
        CHECK(bound->row == table.row);
    }
}

void CheckInvalidFieldTables(const psx::NativeAsset& setup, const psx::NativeAsset& exits,
                             std::span<const std::uint8_t> stream,
                             std::span<const std::uint8_t> exit_bytes)
{
    CHECK(bof3::BuildFieldTable(std::array{setup, setup}) == nullptr);
    CHECK(bof3::BuildFieldTable(std::array{exits, exits}) == nullptr);
    CHECK(bof3::BuildFieldTable(std::array{psx::NativeAsset{exits.key, stream}}) == nullptr);
    CHECK(bof3::BuildFieldTable(std::array{psx::NativeAsset{setup.key, exit_bytes}}) == nullptr);
    CHECK(bof3::BuildFieldTable(std::array{psx::NativeAsset{bof3::kFieldAreas * 2, stream}}) ==
          nullptr);
    CHECK(bof3::BuildFieldTable(std::array{psx::NativeAsset{}}) == nullptr);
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
    CHECK(retail != nullptr);
    if (retail == nullptr)
    {
        return;
    }
    CHECK(retail->count == bof3::kFieldAreas);
    constexpr std::uint32_t kArea = 7;
    constexpr std::size_t kCount = 17;
    constexpr std::array<std::uint8_t, 1> kStream = {0xFF};
    constexpr std::array<std::uint8_t, kCount * bof3::kFieldExitBytes> kExits{};
    const psx::NativeAsset setup{kArea, kStream};
    const psx::NativeAsset exits{bof3::kFieldAreas + kArea, kExits};
    const auto* original = static_cast<const std::uint8_t*>(retail->base);
    const auto* current =
        static_cast<const std::uint8_t*>(bof3::BuildFieldTable(std::array{setup, exits}));
    CHECK(current != nullptr);
    if (current == nullptr)
    {
        return;
    }
    for (std::size_t i = 0; i < retail->count; ++i)
    {
        const auto offset = i * retail->size;
        CHECK((std::memcmp(original + offset, current + offset, retail->size) != 0) ==
              (i == kArea));
    }
    const auto* reset = bof3::BuildFieldTable({});
    CHECK(reset != nullptr);
    if (reset != nullptr)
    {
        CHECK(std::memcmp(original, reset,
                          static_cast<std::size_t>(retail->count) * retail->size) == 0);
    }
    CheckInvalidFieldTables(setup, exits, kStream, kExits);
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
    CHECK(table != nullptr);
    if (table == nullptr)
    {
        return;
    }
    auto* base = static_cast<std::uint8_t*>(table->base);
    const std::vector<std::uint8_t> retail(base, base + table->size);
    std::vector<std::uint8_t> changed = retail;
    CHECK_FALSE(changed.empty());
    if (changed.empty())
    {
        return;
    }
    changed.front() ^= std::numeric_limits<std::uint8_t>::max();
    OneRow one{{changed.data(), 0, table->size}, first.row};
    const ModHost host = MakeRowHost(one);
    CHECK(DataTables_Apply(&host, table) == 1);

    runtime::OverlayRegistry overlays(bof3::NativeProgramImages());
    overlays.SetSlotHooks(bof3::NativeSlotHooks());
    for (const runtime::ProgramImage& image : bof3::NativeProgramImages())
    {
        if (image.is_resident)
        {
            overlays.Activate(image, true);
        }
    }
    CHECK(std::memcmp(base, changed.data(), table->size) == 0);
    DataTables_RestoreAll();
    CHECK(std::memcmp(base, retail.data(), table->size) == 0);
}

} // namespace

TEST_CASE("data_tables_bind_test: bindings, resident overrides, and native fields")
{
    TestDataTablesBindEveryAppliedRow();
    TestDataTableOverrideSurvivesResidentActivation();
    TestNativeFieldsAreBoundPerBoot();
}
