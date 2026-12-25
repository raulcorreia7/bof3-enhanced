#include "console/cdrom/disc_catalog.h"
#include "game/field/field_assets.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <span>
#include <vector>

extern "C"
{
#include <engine/game/00/game_00.h>

// The narrow declarations depend on the overlay's shared types.
#include <area/area.h>
#include <area/map.h>
#include <engine/area/map/map.h>
#include <slus/data.h>
}

// Copy retail native records, never another hook's pointers or disc addresses.
#undef g_AreaLoads

namespace bof3
{
namespace
{
static_assert(AREA_COUNT == kFieldAreas);
static_assert(sizeof(GameLocale) == kFieldExitBytes);

struct NativeField
{
    AreaLoad record;
    std::vector<std::uint8_t> setup;
    std::vector<GameLocale> exits;

    bool Bind(const psx::NativeAsset& asset)
    {
        if (asset.key < kFieldAreas)
        {
            if (asset.bytes.back() != AREA_SETUP_CONTROL_STREAM_END || !setup.empty())
            {
                return false;
            }
            setup.assign(asset.bytes.begin(), asset.bytes.end());
            record.setup_stream = setup.data();
            return true;
        }

        const auto count = record.last_exit + 1U;
        if (!record.exits || !exits.empty() || asset.bytes.size() != count * sizeof(GameLocale))
        {
            return false;
        }
        exits.resize(count);
        std::memcpy(exits.data(), asset.bytes.data(), asset.bytes.size());
        record.exits = reinterpret_cast<std::uint8_t*>(exits.data());
        return true;
    }
};
} // namespace

void* BuildFieldTable(std::span<const psx::NativeAsset> assets)
{
    // OnBoot clears the old table hook before rebuilding from the current disc.
    // The port projects only plain data into its native pointer-width AreaLoad.
    static std::array<AreaLoad*, kFieldAreas> s_entries;
    static std::array<NativeField, kFieldAreas> s_fields;
    std::ranges::copy(g_AreaLoads, s_entries.begin());
    for (const auto& asset : assets)
    {
        const auto area = asset.key % kFieldAreas;
        if (asset.key >= 2 * kFieldAreas || s_entries[area] == nullptr || asset.bytes.empty())
        {
            return nullptr;
        }
        auto& field = s_fields[area];
        if (s_entries[area] != &field.record)
        {
            field = {.record = *s_entries[area]};
            s_entries[area] = &field.record;
        }
        if (!field.Bind(asset))
        {
            return nullptr;
        }
    }
    return static_cast<void*>(s_entries.data());
}
} // namespace bof3
