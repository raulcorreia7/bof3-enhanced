#include "engine/core/fs/fs.h"
#include "engine/core/math/endian.h"
#include "engine/core/math/math.h"
#include "engine/core/memory/string_map.h"
#include "engine/io/worker.h"
#include "engine/platform/os/os.h"
#include "engine/saves/saves.h"
#include "engine/settings/options.h"
#include "engine/ui/menu/ui_registry.h"
#include "engine/ui/screens/internal.h"
#include "engine/ui/screens/menu.h"
#include "engine/ui/screens/settings_internal.h"
#include "engine/ui/screens/views.h"
#include "engine/ui/toolkit/theme.h"
#include "psx/memcard/memcard.h"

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

namespace ui::detail
{
using namespace runtime;

namespace
{

constexpr std::size_t kMemCardDirBytes = (psx::kMemCardSlotCount + 1U) * psx::kMemCardFrameSize;
constexpr std::uint32_t kMemCardBlockInUseFirst = 0x51U;

struct MemCardEntry
{
    std::string name;
    int used_blocks = 0;
    bool exists = false;
};

struct CachedCardFile
{
    core::os::RegularFileStamp stamp{};
    int used_blocks = 0;
    std::uint64_t seen_gen = 0U;
};

struct MemCardListCache
{
    std::filesystem::path dir;
    std::string slot1;
    std::string slot2;
    bool valid = false;
    std::uint64_t generation = 0U;
    core::memory::StringMap<CachedCardFile> files;
    std::vector<MemCardEntry> entries;
};

MemCardListCache& CardListCache(OverlayState& ov)
{
    if (!ov.memcard_cache)
    {
        ov.memcard_cache = std::make_shared<MemCardListCache>();
    }
    return *static_cast<MemCardListCache*>(ov.memcard_cache.get());
}

void InvalidateCardListCache(OverlayState& ov) noexcept
{
    MemCardListCache& cache = CardListCache(ov);
    cache.valid = false;
    cache.files.clear();
    cache.entries.clear();
}

int CountUsedCardBlocks(const std::filesystem::path& path, std::uintmax_t file_size)
{
    if (file_size != psx::kMemCardSize)
    {
        return 0;
    }
    const core::memory::UniqueFile file = core::fs::OpenFile(path, "rb");
    if (!file)
    {
        return 0;
    }
    std::array<std::uint8_t, kMemCardDirBytes> header{};
    if (std::fread(header.data(), 1U, header.size(), file.get()) != header.size())
    {
        return 0;
    }
    if (header[0] != 'M' || header[1] != 'C')
    {
        return 0;
    }
    int used = 0;
    for (std::size_t slot = 1U; slot <= psx::kMemCardSlotCount; ++slot)
    {
        const std::uint8_t* frame = header.data() + (slot * psx::kMemCardFrameSize);
        used += core::endian::ReadLe32(frame) == kMemCardBlockInUseFirst ? 1 : 0;
    }
    return used;
}

void AppendMissingSlotEntry(std::vector<MemCardEntry>& entries,
                            const core::memory::StringMap<CachedCardFile>& files,
                            std::string_view slot_name)
{
    if (!slot_name.empty() && !files.contains(slot_name))
    {
        entries.push_back({std::string(slot_name), 0, false});
    }
}

void RebuildCardEntries(MemCardListCache& cache, std::string slot1, std::string slot2)
{
    cache.entries.clear();
    cache.entries.reserve(cache.files.size() + 2U);
    for (const auto& [name, info] : cache.files)
    {
        cache.entries.push_back({name, info.used_blocks, true});
    }
    AppendMissingSlotEntry(cache.entries, cache.files, slot1);
    if (slot2 != slot1)
    {
        AppendMissingSlotEntry(cache.entries, cache.files, slot2);
    }
    std::ranges::sort(cache.entries, {}, &MemCardEntry::name);
    cache.slot1 = std::move(slot1);
    cache.slot2 = std::move(slot2);
    cache.valid = true;
}

const std::vector<MemCardEntry>&
ListMemoryCardImages(OverlayState& ov, const std::filesystem::path& dir, const Settings& st)
{
    MemCardListCache& cache = CardListCache(ov);
    std::string slot1 = psx::DiskCardStore::NormalizeCardName(0, st.memcard_slot1);
    std::string slot2 = psx::DiskCardStore::NormalizeCardName(1, st.memcard_slot2);
    bool changed = !cache.valid || cache.slot1 != slot1 || cache.slot2 != slot2;
    if (cache.dir != dir)
    {
        cache.dir = dir;
        cache.files.clear();
        changed = true;
    }
    const std::uint64_t gen = ++cache.generation;
    std::size_t seen_count = 0U;
    std::error_code ec;
    if (!dir.empty() && core::fs::IsDirectory(dir))
    {
        std::filesystem::directory_iterator it(dir, ec);
        const std::filesystem::directory_iterator end;
        for (; !ec && it != end; it.increment(ec))
        {
            const std::filesystem::directory_entry& entry = *it;
            if (!psx::IsMemCardPath(entry.path()))
            {
                continue;
            }
            core::os::RegularFileStamp stamp{};
            if (!core::os::ReadRegularFileStamp(entry.path(), stamp))
            {
                continue;
            }
            std::string name = entry.path().filename().generic_string();
            ++seen_count;
            if (const auto found = cache.files.find(name); found != cache.files.end())
            {
                found->second.seen_gen = gen;
                if (found->second.stamp != stamp)
                {
                    found->second.stamp = stamp;
                    found->second.used_blocks = CountUsedCardBlocks(entry.path(), stamp.size);
                    changed = true;
                }
            }
            else
            {
                const int used = CountUsedCardBlocks(entry.path(), stamp.size);
                cache.files.emplace(std::move(name), CachedCardFile{stamp, used, gen});
                changed = true;
            }
        }
    }
    if (seen_count != cache.files.size())
    {
        std::erase_if(cache.files, [gen](const auto& kv) { return kv.second.seen_gen != gen; });
        changed = true;
    }
    if (changed)
    {
        RebuildCardEntries(cache, std::move(slot1), std::move(slot2));
    }
    return cache.entries;
}

std::string NextFreeCardName(const std::filesystem::path& dir, std::string_view stem,
                             std::string_view slot1 = {}, std::string_view slot2 = {})
{
    for (std::uint64_t i = 1U;; ++i)
    {
        const std::string cand = std::format("{}{}.mcr", stem, i);
        if (cand != slot1 && cand != slot2 && (dir.empty() || !core::fs::Exists(dir / cand)))
        {
            return cand;
        }
    }
}

void WriteCardImage(OverlayState& ov, const std::filesystem::path& dir, const std::string& name,
                    std::span<const std::uint8_t> data, const std::string& ok_msg,
                    const std::string& fail_msg)
{
    const bool ok = core::fs::WriteFileAtomic(dir / name, data);
    if (ok)
    {
        InvalidateCardListCache(ov);
    }
    PushToast(ov, ok ? ok_msg : fail_msg, ok ? ActiveTheme(ov).accent : ui::kDanger);
}

void CreateOrCopyCard(OverlayState& ov, const std::filesystem::path& dir, const Settings& st,
                      const std::string& src_name)
{
    if (dir.empty())
    {
        PushToast(ov, "Memory card directory unavailable", ui::kDanger);
        return;
    }
    if (ov.cfg.host.disk_worker != nullptr)
    {
        ov.cfg.host.disk_worker->Flush();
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
    const std::string safe_src = psx::DiskCardStore::NormalizeCardName(0, src_name);
    dst_name =
        NextFreeCardName(dir, std::filesystem::path(safe_src).stem().generic_string() + "_copy");
    if (const auto bytes = core::fs::ReadFileBytes(dir / safe_src, nullptr, psx::kMemCardSize))
    {
        if (!psx::IsMemCardImage(*bytes))
        {
            PushToast(ov, std::format("Invalid memory card image {}", safe_src), ui::kDanger);
            return;
        }
        data = *bytes;
    }
    else
    {
        PushToast(ov, std::format("Cannot read {}", safe_src), ui::kDanger);
        return;
    }
    WriteCardImage(ov, dir, dst_name, data, std::format("Copied {} -> {}", safe_src, dst_name),
                   std::format("Failed to copy {}", safe_src));
}

void DeleteCardImage(OverlayState& ov, const std::filesystem::path& dir, Settings& st,
                     const std::string& name)
{
    if (ov.cfg.host.disk_worker != nullptr)
    {
        ov.cfg.host.disk_worker->Flush();
    }
    const std::string safe_name = psx::DiskCardStore::NormalizeCardName(0, name);
    std::error_code ec;
    if (dir.empty() || safe_name != name || !std::filesystem::remove(dir / safe_name, ec))
    {
        if (!dir.empty())
        {
            PushToast(ov, std::format("Could not delete {}", name), ui::kDanger);
        }
        return;
    }
    InvalidateCardListCache(ov);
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
                                const std::filesystem::path& dir, Settings& st,
                                const std::vector<MemCardEntry>& cards)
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
        const auto source = std::ranges::find(cards, slot, &MemCardEntry::name);
        if (source == cards.end() || !source->exists)
        {
            continue;
        }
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
    if (std::ranges::none_of(cards, &MemCardEntry::exists))
    {
        return;
    }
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
    if (context.conditions.open_card_save && !context.conditions.assists_locked)
    {
        builder.Add(MakeCommandRow(ov, kCardSave));
    }
    const std::filesystem::path dir =
        !ov.cfg.host.save_dir.empty() ? ov.cfg.host.save_dir : OverlayDataDir(ov);
    const std::vector<MemCardEntry>& cards = ListMemoryCardImages(ov, dir, st);
    AppendMemoryCardSlotRows(builder, st, cards);
    AppendSaveSharing(builder, ov);
    AppendMemoryCardCreateRows(ov, builder, dir, st, cards);
    AppendMemoryCardDeleteRows(ov, builder, dir, st, cards);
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

std::vector<ui::GridAction> MakeSaveStateActions(bool empty)
{
    ui::GridAction save_action;
    save_action.id = "save.save";
    save_action.label = "Save";
    save_action.help = "Save the current game in the selected slot.";
    save_action.confirm = [](const ui::GridCard& card, int card_index)
    {
        return card.occupied ? std::format("Overwrite Save State Slot {}?", card_index + 1)
                             : std::string{};
    };
    if (empty)
    {
        return {std::move(save_action)};
    }
    ui::GridAction load_action;
    load_action.id = "save.load";
    load_action.label = "Load";
    load_action.help = "Load the selected save state slot.";
    load_action.enabled = [](const ui::GridCard& card) { return card.occupied; };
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
    kOps[static_cast<std::size_t>(core::math::Clamp(action, 0, 2))](ov, slot);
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
    grid.cards.reserve(runtime::kSaveStateSlotCount);
    for (std::size_t i = 0U; i < runtime::kSaveStateSlotCount; ++i)
    {
        grid.cards.push_back(MakeSaveStateCard(ov, i));
    }
    const bool empty = std::ranges::none_of(grid.cards, [](const ui::GridCard& card)
                                            { return card.occupied || card.corrupted; });
    grid.actions = MakeSaveStateActions(empty);
    if (empty)
    {
        grid.alternate_action = 0;
        grid.destructive_action = -1;
    }
    grid.run = [&ov, empty](int card_index, int action)
    { RunSaveStateGridAction(ov, card_index, empty ? 1 : action); };
    builder.SetLayout(ui::PageLayoutKind::Grid);
    builder.Grid() = std::move(grid);
}

} // namespace ui::detail
