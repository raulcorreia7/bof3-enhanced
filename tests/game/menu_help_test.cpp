#include "../suite.h"
#include "compat/psx/cdrom/disc.h"
#include "engine/platform/os/os.h"
#include "games/bof3/descriptor.h"
#include "games/bof3/text/text_codec.h"
#include "games/bof3/text/text_inventory.h"
#include "games/bof3/text/text_table.h"
#include "menu_help_fixture.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace
{
constexpr int kSkipExitCode = 77;
constexpr std::size_t kMinDialogueSlots = 64U;

bool CheckTabHelpSlot(std::string_view label, int tab, std::uint16_t id,
                      const bof3::DiscTextTable& table, std::span<const std::uint8_t> archive)
{
    if (id == 0 || id >= table.slots.size())
    {
        std::fprintf(stderr, "%.*s tab %d: message id %u out of range (table size %zu)\n",
                     static_cast<int>(label.size()), label.data(), tab, static_cast<unsigned>(id),
                     table.slots.size());
        return false;
    }
    const auto& slot = table.slots[id];
    if (slot.length == 0 || slot.offset + slot.length > archive.size())
    {
        std::fprintf(stderr, "%.*s tab %d: message id %u has empty or invalid span\n",
                     static_cast<int>(label.size()), label.data(), tab, static_cast<unsigned>(id));
        return false;
    }
    const auto decoded = bof3::DecodeText(table.form, archive.subspan(slot.offset, slot.length));
    if (!decoded || decoded->empty() || decoded->find("{RAW:") != std::string::npos)
    {
        std::fprintf(stderr, "%.*s tab %d: message id %u failed to decode cleanly\n",
                     static_cast<int>(label.size()), label.data(), tab, static_cast<unsigned>(id));
        return false;
    }
    return true;
}

bool CheckTabHelpIds(std::string_view label, int count, std::uint16_t (*read_id)(int),
                     const bof3::DiscTextTable& table, std::span<const std::uint8_t> archive)
{
    if (count <= 0)
    {
        return false;
    }
    std::set<std::uint16_t> seen;
    for (int tab = 0; tab < count; ++tab)
    {
        const std::uint16_t id = read_id(tab);
        if (!CheckTabHelpSlot(label, tab, id, table, archive))
        {
            return false;
        }
        seen.insert(id);
    }
    if (std::cmp_not_equal(seen.size(), count))
    {
        std::fprintf(stderr, "%.*s: expected %d distinct help ids, got %zu\n",
                     static_cast<int>(label.size()), label.data(), count, seen.size());
        return false;
    }
    return true;
}

const bof3::DiscTextTable* FindStartDialogueTable(const std::vector<bof3::DiscTextTable>& tables)
{
    for (const auto& table : tables)
    {
        if (table.form == bof3::TextForm::Resource && table.id.ends_with(".shared.0") &&
            table.slots.size() > kMinDialogueSlots)
        {
            return &table;
        }
    }
    return nullptr;
}
}

namespace
{
int RunTest(int /*argc*/, char** /*argv*/)
{
    const char* path = core::os::GetEnv("BOF3_DISC");
    if (path == nullptr || *path == '\0' || !std::filesystem::exists(path))
    {
        std::puts("menu help test skipped (BOF3_DISC unavailable)");
        return kSkipExitCode;
    }
    const auto& game = bof3::GameDescriptor();
    const std::array<std::filesystem::path, 1> candidates{path};
    const auto disc = psx::LocateDisc(candidates, game.boot_exe, game.catalog);
    if (!disc || !psx::VerifyDisc(*disc, game.serial, game.boot_exe).ok)
    {
        std::fputs("menu help test requires the US disc\n", stderr);
        return 1;
    }
    const auto bytes = disc->ReadFile("BIN/ETC/FIRST.EMI");
    if (!bytes)
    {
        std::fputs("cannot read BIN/ETC/FIRST.EMI\n", stderr);
        return 1;
    }
    std::vector<bof3::DiscTextTable> tables;
    if (!bof3::ReadTextArchive("BIN/ETC/FIRST.EMI", *bytes, tables))
    {
        std::fputs("cannot read text tables from BIN/ETC/FIRST.EMI\n", stderr);
        return 1;
    }
    const bof3::DiscTextTable* dialogue = FindStartDialogueTable(tables);
    if (dialogue == nullptr)
    {
        std::fputs("missing start menu dialogue table\n", stderr);
        return 1;
    }
    const auto payload = std::span<const std::uint8_t>(*bytes);
    const bool ok = CheckTabHelpIds("skills", MenuHelpSkillsTabCount(), MenuHelpSkillsTabMessageID,
                                    *dialogue, payload) &&
                    CheckTabHelpIds("party", MenuHelpPartyTabCount(), MenuHelpPartyTabMessageID,
                                    *dialogue, payload) &&
                    CheckTabHelpIds("items", MenuHelpItemsTabCount(), MenuHelpItemsTabMessageID,
                                    *dialogue, payload) &&
                    CheckTabHelpIds("equip", MenuHelpEquipTabCount(), MenuHelpEquipTabMessageID,
                                    *dialogue, payload);
    return ok ? 0 : 1;
}

const test_suite::Entry kEntry{"menu_help_test", RunTest};

} // namespace
