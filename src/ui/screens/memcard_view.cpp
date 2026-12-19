#include "console/memcard.h"

#include "base/fs.h"
#include "base/math.h"
#include "engine/saves/saves.h"
#include "engine/settings/options.h"
#include "engine/worker.h"
#include "ui/menu/ui_registry.h"
#include "ui/screens/internal.h"
#include "ui/screens/menu.h"
#include "ui/screens/settings_internal.h"
#include "ui/screens/views.h"
#include "ui/toolkit/theme.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace engine::overlay_detail
{
namespace
{

struct MemCardEntry
{
    std::string name;
    int used_blocks = 0;
    bool exists = false;
};

int CountUsedCardBlocks(const std::filesystem::path& path)
{
    const auto bytes = core::ReadFileBytes(path, nullptr, psx::kMemCardSize);
    if (!bytes || !psx::IsMemCardImage(*bytes))
    {
        return 0;
    }
    int used = 0;
    for (int slot = 1; std::cmp_less_equal(slot, psx::kMemCardSlotCount); ++slot)
    {
        used += psx::IsMemCardSlotOccupied(*bytes, slot) ? 1 : 0;
    }
    return used;
}

void AddUniqueName(std::vector<std::string>& names, std::string n)
{
    if (!n.empty() && std::ranges::find(names, n) == names.end())
    {
        names.push_back(std::move(n));
    }
}

std::vector<std::string> CollectCardNames(const std::filesystem::path& dir, const Settings& st)
{
    std::vector<std::string> names;
    AddUniqueName(names, psx::CDiskCardStore::NormalizeCardName(0, st.memcard_slot1));
    AddUniqueName(names, psx::CDiskCardStore::NormalizeCardName(1, st.memcard_slot2));
    std::error_code ec;
    if (!dir.empty() && std::filesystem::is_directory(dir, ec))
    {
        for (const auto& entry : std::filesystem::directory_iterator(dir, ec))
        {
            if (entry.is_regular_file(ec) && entry.path().extension() == ".mcr")
            {
                AddUniqueName(names, entry.path().filename().generic_string());
            }
        }
    }
    std::ranges::sort(names);
    return names;
}

std::vector<MemCardEntry> ListMemoryCardImages(const std::filesystem::path& dir, const Settings& st)
{
    std::vector<std::string> names = CollectCardNames(dir, st);
    std::vector<MemCardEntry> out;
    out.reserve(names.size());
    std::error_code ec;
    for (std::string& name : names)
    {
        const std::filesystem::path full = dir.empty() ? std::filesystem::path{} : (dir / name);
        const bool exists = !full.empty() && std::filesystem::exists(full, ec);
        out.push_back({std::move(name), exists ? CountUsedCardBlocks(full) : 0, exists});
    }
    return out;
}

std::string NextFreeCardName(const std::filesystem::path& dir, std::string_view stem,
                             std::string_view slot1 = {}, std::string_view slot2 = {})
{
    std::error_code ec;
    constexpr int kMaxCards = 99;
    for (int i = 1; i <= kMaxCards; ++i)
    {
        const std::string cand = std::format("{}{}.mcr", stem, i);
        if (cand != slot1 && cand != slot2 &&
            (dir.empty() || !std::filesystem::exists(dir / cand, ec)))
        {
            return cand;
        }
    }
    return std::format("{}_new.mcr", stem);
}

void WriteCardImage(OverlayState& ov, const std::filesystem::path& dir, const std::string& name,
                    std::span<const std::uint8_t> data, const std::string& ok_msg,
                    const std::string& fail_msg)
{
    const bool ok = core::WriteFileAtomic(dir / name, data);
    PushToast(ov, ok ? ok_msg : fail_msg, ok ? ActiveTheme(ov).accent : theme::kDanger);
}

void CreateOrCopyCard(OverlayState& ov, const std::filesystem::path& dir, const Settings& st,
                      const std::string& src_name)
{
    if (dir.empty())
    {
        PushToast(ov, "Memory card directory unavailable", theme::kDanger);
        return;
    }
    if (ov.cfg.disk_worker != nullptr)
    {
        ov.cfg.disk_worker->Flush();
    }
    std::vector<std::uint8_t> data;
    std::string dst_name;
    if (src_name.empty())
    {
        dst_name = NextFreeCardName(dir, "card", st.memcard_slot1, st.memcard_slot2);
        psx::FormatBlankMemCard(data);
        WriteCardImage(ov, dir, dst_name, data, std::format("Created {}", dst_name),
                       std::format("Failed to create {}", dst_name));
        return;
    }
    const std::string safe_src = psx::CDiskCardStore::NormalizeCardName(0, src_name);
    dst_name =
        NextFreeCardName(dir, std::filesystem::path(safe_src).stem().generic_string() + "_copy");
    if (const auto bytes = core::ReadFileBytes(dir / safe_src, nullptr, psx::kMemCardSize))
    {
        if (!psx::IsMemCardImage(*bytes))
        {
            PushToast(ov, std::format("Invalid memory card image {}", safe_src), theme::kDanger);
            return;
        }
        data = *bytes;
    }
    else
    {
        psx::FormatBlankMemCard(data);
    }
    WriteCardImage(ov, dir, dst_name, data, std::format("Copied {} -> {}", safe_src, dst_name),
                   std::format("Failed to copy {}", safe_src));
}

void DeleteCardImage(OverlayState& ov, const std::filesystem::path& dir, Settings& st,
                     const std::string& name)
{
    if (ov.cfg.disk_worker != nullptr)
    {
        ov.cfg.disk_worker->Flush();
    }
    const std::string safe_name = psx::CDiskCardStore::NormalizeCardName(0, name);
    std::error_code ec;
    if (dir.empty() || safe_name != name || !std::filesystem::remove(dir / safe_name, ec))
    {
        if (!dir.empty())
        {
            PushToast(ov, std::format("Could not delete {}", name), theme::kDanger);
        }
        return;
    }
    st.memcard_slot1 = st.memcard_slot1 == name ? "card1.mcr" : st.memcard_slot1;
    st.memcard_slot2 = st.memcard_slot2 == name ? "card2.mcr" : st.memcard_slot2;
    SaveCurrentSettings(ov);
    PushToast(ov, std::format("Deleted {}", name), ActiveTheme(ov).accent);
}

ui::Row CardSlotPickerRow(std::string label, std::string& slot_field,
                          const std::vector<MemCardEntry>& cards, std::string help)
{
    std::vector<std::string> labels;
    std::vector<std::string> names;
    labels.reserve(cards.size());
    names.reserve(cards.size());
    for (const MemCardEntry& card : cards)
    {
        labels.push_back(std::format("{} ({}/15)", card.name, card.used_blocks));
        names.push_back(card.name);
    }
    return ui::Choice(
        std::move(label), std::move(labels),
        [&slot_field, names]()
        {
            const auto it = std::ranges::find(names, slot_field);
            return it == names.end() ? 0 : static_cast<int>(it - names.begin());
        },
        [&slot_field, names](int idx)
        {
            if (idx >= 0 && std::cmp_less(idx, names.size()))
            {
                slot_field = names[static_cast<std::size_t>(idx)];
            }
        },
        std::move(help));
}

} // namespace

void AppendMemoryCardSlotRows(ui::PageBuilder& builder, Settings& st,
                              const std::vector<MemCardEntry>& cards)
{
    ui::Row slot1 = CardSlotPickerRow("Slot 1 Card", st.memcard_slot1, cards,
                                      "Active PS1 memory card image in Slot 1.");
    slot1.id = "memcard.slot1";
    builder.Add(std::move(slot1));
    ui::Row slot2 = CardSlotPickerRow("Slot 2 Card", st.memcard_slot2, cards,
                                      "Active PS1 memory card image in Slot 2.");
    slot2.id = "memcard.slot2";
    builder.Add(std::move(slot2));
}

void AppendMemoryCardCreateRows(OverlayState& ov, ui::PageBuilder& builder,
                                const std::filesystem::path& dir, Settings& st)
{
    ui::Row create = ui::Action(
        "Create New Card", [&ov, dir, &st] { CreateOrCopyCard(ov, dir, st, {}); }, {}, {},
        "Create a new formatted 128 KB PS1 memory card image.");
    create.id = "memcard.create";
    builder.Add(std::move(create));
    const std::array<std::pair<const char*, std::string>, 2> copy_slots = {{
        {"Copy Slot 1 Card", st.memcard_slot1.empty() ? "card1.mcr" : st.memcard_slot1},
        {"Copy Slot 2 Card", st.memcard_slot2.empty() ? "card2.mcr" : st.memcard_slot2},
    }};
    for (std::size_t idx = 0U; idx < copy_slots.size(); ++idx)
    {
        const auto& [label, slot] = copy_slots[idx];
        ui::Row row = ui::Action(
            label, [&ov, dir, &st, slot] { CreateOrCopyCard(ov, dir, st, slot); },
            [slot] { return slot; }, std::format("Create a backup copy of {}?", slot),
            "Duplicate this memory card image.");
        row.id = std::format("memcard.copy{}", idx + 1U);
        builder.Add(std::move(row));
    }
}

void AppendMemoryCardDeleteRows(OverlayState& ov, ui::PageBuilder& builder,
                                const std::filesystem::path& dir, Settings& st,
                                const std::vector<MemCardEntry>& cards)
{
    builder.Header("Card Images", "group:card_images");
    for (const MemCardEntry& card : cards)
    {
        if (!card.exists)
        {
            continue;
        }
        ui::Row row = ui::Action(
            std::format("Delete {}", card.name),
            [&ov, dir, &st, name = card.name] { DeleteCardImage(ov, dir, st, name); },
            [blocks = card.used_blocks] { return std::format("{}/15 blocks", blocks); },
            std::format("Delete memory card '{}'? All saves on it will be lost.", card.name),
            "Remove this memory card file from disk.");
        row.id = "memcard.delete:" + card.name;
        builder.Add(std::move(row));
    }
}

void BuildMemoryCardsPage(ui::PageBuilder& builder, ui::MenuContext& context)
{
    if (context.overlay == nullptr || context.settings == nullptr)
    {
        return;
    }
    OverlayState& ov = *context.overlay;
    Settings& st = *context.settings;
    if (!ov.cfg.vanilla && ov.cfg.open_card_save)
    {
        builder.Add(MakeCommandRow(ov, kCardSave));
    }
    const std::filesystem::path dir =
        !ov.cfg.save_dir.empty() ? ov.cfg.save_dir : OverlayDataDir(ov);
    const std::vector<MemCardEntry> cards = ListMemoryCardImages(dir, st);
    AppendMemoryCardSlotRows(builder, st, cards);
    AppendMemoryCardCreateRows(ov, builder, dir, st);
    AppendMemoryCardDeleteRows(ov, builder, dir, st, cards);
    builder.ModifiedFilter();
}

ui::GridCard MakeSaveStateCard(const OverlayState& ov, std::size_t idx)
{
    const SaveSlotCard& card = ov.slots[idx];
    const int slot = static_cast<int>(idx) + 1;
    const bool active = slot == ov.active_slot;
    return ui::GridCard{
        .id = std::format("save.slot.{}", slot),
        .title = active ? std::format("Slot {} *", slot) : std::format("Slot {}", slot),
        .subtitle = SlotDetail(ov, slot),
        .occupied = card.summary.occupied,
        .corrupted = card.summary.corrupted,
        .active = active,
        .enabled = true,
        .thumbnail = card.texture,
    };
}

std::vector<ui::GridAction> MakeSaveStateActions()
{
    ui::GridAction load_action;
    load_action.id = "save.load";
    load_action.label = "Load";
    load_action.help = "Load the selected save state slot.";
    load_action.enabled = [](const ui::GridCard& card) { return card.occupied; };
    ui::GridAction save_action;
    save_action.id = "save.save";
    save_action.label = "Save";
    save_action.help = "Overwrite the selected save state slot with the current game.";
    save_action.confirm = [](const ui::GridCard& card, int card_index)
    {
        return card.occupied ? std::format("Overwrite Save State Slot {}?", card_index + 1)
                             : std::string{};
    };
    ui::GridAction delete_action;
    delete_action.id = "save.delete";
    delete_action.label = "Delete";
    delete_action.help = "Delete the selected save state slot (asks for confirmation).";
    delete_action.enabled = [](const ui::GridCard& card)
    { return card.occupied || card.corrupted; };
    delete_action.confirm = [](const ui::GridCard&, int card_index)
    { return std::format("Delete Save State Slot {}?", card_index + 1); };
    return {std::move(load_action), std::move(save_action), std::move(delete_action)};
}

void RunSaveStateGridAction(OverlayState& ov, int card_index, int action)
{
    static constexpr std::array<void (*)(OverlayState&, int), 3> kOps = {DoLoadSlot, DoSaveSlot,
                                                                         DoDeleteSlot};
    const int slot = card_index + 1;
    ov.active_slot = slot;
    kOps[static_cast<std::size_t>(core::Clamp(action, 0, 2))](ov, slot);
}

void BuildSaveStatesPage(ui::PageBuilder& builder, ui::MenuContext& context)
{
    if (context.overlay == nullptr)
    {
        return;
    }
    OverlayState& ov = *context.overlay;
    ui::GridModel grid;
    grid.columns = static_cast<int>(ui::kDefaultGridColumns);
    grid.cards.reserve(engine::kSaveStateSlotCount);
    for (std::size_t i = 0U; i < engine::kSaveStateSlotCount; ++i)
    {
        grid.cards.push_back(MakeSaveStateCard(ov, i));
    }
    grid.actions = MakeSaveStateActions();
    grid.alternate_action = 1;
    grid.destructive_action = 2;
    grid.run = [&ov](int card_index, int action)
    { RunSaveStateGridAction(ov, card_index, action); };
    builder.SetLayout(ui::PageLayoutKind::Grid);
    builder.Grid() = std::move(grid);
}

} // namespace engine::overlay_detail
