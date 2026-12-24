#include "game/disc_catalog.h"

#include "../suite.h"

#include <cstddef>
#include <cstdio>
#include <sys/cd_format.h>

// The native game appends the CD audio track boundary after the file slots.
// NOLINTNEXTLINE(readability-identifier-naming)
extern "C" DiscLba g_EmiSlotLbas[EMI_SLOT_COUNT + 1];

namespace
{
int RunTest(int /*argc*/, char** /*argv*/)
{
    static_assert(bof3::kDiscCatalog.size() == EMI_SLOT_COUNT);
    for (std::size_t slot = 0; slot < bof3::kDiscCatalog.size(); ++slot)
    {
        const auto& file = bof3::kDiscCatalog[slot];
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

const test_suite::Entry kEntry{"disc_catalog_test", RunTest};

} // namespace
