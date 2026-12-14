#include "game/disc_catalog.h"

#include <cstddef>
#include <cstdio>
#include <sys/cd_format.h>

// The native game appends the CD audio track boundary after the file slots.
// NOLINTNEXTLINE(readability-identifier-naming)
extern "C" DiscLba g_EmiSlotLbas[EMI_SLOT_COUNT + 1];

int main()
{
    static_assert(game::kDiscCatalog.size() == EMI_SLOT_COUNT);
    for (std::size_t slot = 0; slot < game::kDiscCatalog.size(); ++slot)
    {
        const auto& file = game::kDiscCatalog[slot];
        if (file.lba != g_EmiSlotLbas[slot])
        {
            std::fprintf(stderr, "slot %zu (%.*s): catalog LBA %u, native LBA %u\n", slot,
                         static_cast<int>(file.path.size()), file.path.data(), file.lba,
                         g_EmiSlotLbas[slot]);
            return 1;
        }
    }
    return 0;
}
