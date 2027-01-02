#include "game/hooks.h"
#include "game/text/text_provider.h"
#include "game/text/text_runtime.h"
#include "game/text/text_service.h"
#include "game/text_presentation.h"

#include "engine/core/math/endian.h"
#include "engine/ui/toolkit/localization.h"
#include "psx/bus/address_space.h"
#include "psx/cdrom/disc.h"
#include "psx/cdrom/disc_catalog.h"
#include "sdk/runtime/text_output.h"

#include <algorithm>
#include <array>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <doctest.h>
#include <hooks/mods.h>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    std::int64_t Port_HookValue(int id, std::int64_t value, ...);
    int Port_HookEvent(int id, ...);
    void Port_HookTextOcclude(int x, int y, int width, int height, std::uint8_t flags);
}

// NOLINTEND(readability-identifier-naming)

namespace
{
class Disc final : public psx::IDiscSource
{
public:
    std::array<std::uint8_t, static_cast<std::size_t>(psx::kSectorSize) * 2U> bytes{};
    int sector_reads = 0;

    std::optional<psx::DiscFile> Find(std::string_view path) override
    {
        CHECK(path == "BIN/TEMP.EMI");
        return psx::DiscFile{0, psx::kSectorSize * 2};
    }

    bool ReadSector(std::uint32_t lba, std::uint8_t* raw) override
    {
        CHECK(lba < 2);
        ++sector_reads;
        const auto offset =
            static_cast<std::size_t>(lba) * static_cast<std::size_t>(psx::kSectorSize);
        psx::ComposeSector(lba, std::span{bytes}.subspan(offset).first<psx::kSectorSize>(), raw);
        return true;
    }

    [[nodiscard]] std::string Describe() const override { return "fixture"; }
};

class Layer final : public runtime::TextOutput
{
public:
    ui::Localization catalog;
    runtime::TextCluster cluster{1, 6, false};
    std::string rendered;
    std::vector<runtime::TextRect> covers;
    bool outline = false;

    [[nodiscard]] bool HasOutline() const override { return outline; }

    runtime::TextOutputApi Api()
    {
        auto api = runtime::MakeTextOutputApi(*this);
        api.occlude = [](void* ctx, runtime::TextRect rect) noexcept
        { static_cast<Layer*>(static_cast<runtime::TextOutput*>(ctx))->covers.push_back(rect); };
        return api;
    }

    [[nodiscard]] bool Contains(std::string_view prefix) const override
    {
        return catalog.ContainsPrefix(prefix);
    }

    [[nodiscard]] std::string_view Lookup(std::string_view key) const override
    {
        return catalog.Text(key, {});
    }

    [[nodiscard]] runtime::TextCluster MeasureNext(std::string_view /*text*/) const override
    {
        return cluster;
    }

    bool Draw(std::string_view text, int x, int y, int width, int height, int palette = 0) override
    {
        CHECK((x == 8 && y == 16 && width == (outline ? 8 : cluster.advance) && height == 12 &&
               palette == 3));
        rendered += text;
        return true;
    }
};

void CheckTextWindows(Disc& disc, psx::DiscCatalog catalog, Layer& layer)
{
    auto api = layer.Api();
    constexpr auto kBase = offsetof(runtime::TextOutputApi, has_outline);
    constexpr auto kOutline = offsetof(runtime::TextOutputApi, occlude);
    for (const auto bytes : {kBase, kOutline})
    {
        api.struct_size = static_cast<std::uint32_t>(bytes);
        auto storage = std::make_unique<std::byte[]>(bytes);
        const auto* previous =
            static_cast<const runtime::TextOutputApi*>(std::memcpy(storage.get(), &api, bytes));
        CHECK(previous->HasOutline() == (bytes == kOutline));
        CHECK(previous->Occluder() == nullptr);
        bof3::ConnectText(&disc, catalog, previous);
        storage.reset();
        Port_HookTextOcclude(0xFFF8, 24, 64, 32, 1);
        CHECK(layer.covers.empty());
    }

    api.struct_size = sizeof(api);
    bof3::ConnectText(&disc, catalog, &api);
    bof3::HookSystem::SetVanillaMode(true);
    Port_HookTextOcclude(0xFFF8, 24, 64, 32, 1);
    bof3::HookSystem::SetVanillaMode(false);
    CHECK(layer.covers.empty());
    Port_HookTextOcclude(0xFFF8, 24, 64, 32, 1);
    CHECK((layer.covers == std::vector{runtime::TextRect{-8, 24, 64, 32}}));
    Port_HookTextOcclude(0, 0, 64, 32, 0x90);
    CHECK((std::ranges::find(layer.covers, runtime::TextRect{4, 0, 60, 1}) != layer.covers.end()));
    CHECK((std::ranges::find(layer.covers, runtime::TextRect{0, 31, 60, 1}) != layer.covers.end()));
}

void TestSelection(Disc& disc, const std::uint8_t* source)
{
    const std::array files{
        psx::DiscCatalogEntry{"BIN/TEMP.EMI", 0, psx::kSectorSize * 2, {}, false}};
    Layer layer;
    const runtime::TextOutputApi layer_api = layer.Api();
    const auto draw = [source]()
    { return Port_HookEvent(HOOK_TEXT_DRAW, 8, 16, 'X', HOOK_TEXT_NORMAL, 3, source, 7); };
    bof3::ConnectText(&disc, {"SLUS-00422", files}, &layer_api);
    bof3::TextTransfer(0x80010000U, 7, 0, 0);
    CHECK(draw() == 0);
    layer.outline = true;
    CHECK(bof3::HasText(&layer_api));
    CheckTextWindows(disc, {"SLUS-00422", files}, layer);
    CHECK(draw() == 1);
    CHECK(Port_HookEvent(HOOK_TEXT_DRAW, 8, 16, 0xE9, HOOK_TEXT_ASCII, 3, source, 7) == 1);
    CHECK(Port_HookEvent(HOOK_TEXT_DRAW, 8, 16, 0x80, HOOK_TEXT_NORMAL, 3, source, 7) == 0);
    CHECK(Port_HookValue(HOOK_TEXT_ADVANCE, 8, 'X', HOOK_TEXT_NORMAL, source) == 8);
    CHECK(layer.rendered == "Xé");
    bof3::HookSystem::SetVanillaMode(true);
    CHECK(draw() == 0);
    bof3::HookSystem::SetVanillaMode(false);
    layer.outline = false;
    layer.rendered.clear();
    layer.catalog.SetScriptCatalog({{"slus-00422.bin.temp.emi.0.dialogue.0", "QP{END}"}});
    bof3::ConnectText(&disc, {"SLUS-00422", files}, &layer_api);
    const int reads_after_first = disc.sector_reads;
    CHECK(reads_after_first > 0);
    CHECK((draw() == 1 && layer.rendered == "Q"));

    // Live rebuild via ConnectText reuses cached EMI bytes without re-reading the disc.
    layer.catalog.SetScriptCatalog({{"slus-00422.bin.temp.emi.0.dialogue.0", "R{END}"}});
    bof3::ConnectText(&disc, {"SLUS-00422", files}, &layer_api);
    CHECK(disc.sector_reads == reads_after_first);
    CHECK((draw() == 1 && layer.rendered == "QR"));

    // Live rebuild via content_revision updates translations without re-reading disc;
    // identical revision is a no-op.
    const auto rev_before = bof3::ActiveTextContentRevision();
    layer.catalog.SetScriptCatalog({{"slus-00422.bin.temp.emi.0.dialogue.0", "T{END}"}});
    bof3::RefreshTextRevision(rev_before, &layer_api);
    CHECK((draw() == 1 && layer.rendered == "QRR"));
    bof3::RefreshTextRevision(rev_before + 1U, &layer_api);
    CHECK(bof3::ActiveTextContentRevision() == rev_before + 1U);
    CHECK(disc.sector_reads == reads_after_first);
    CHECK((draw() == 1 && layer.rendered == "QRRT"));

    // Vanilla mode bypasses active text presentation even after live content_revision rebuild.
    bof3::HookSystem::SetVanillaMode(true);
    CHECK(draw() == 0);
    CHECK(Port_HookValue(HOOK_TEXT_ADVANCE, 8, 'X', HOOK_TEXT_NORMAL, source) == 8);
    CHECK(Port_HookValue(HOOK_TEXT_WRAP, 0, 200, 176, 24, HOOK_TEXT_NORMAL, source) == 0);
    bof3::HookSystem::SetVanillaMode(false);
    CHECK(draw() == 1);

    // Replacing only the table header leaves its payload live during a locale switch.
    bof3::TextTransfer(0x80010000U, 4, 1, 0);
    layer.catalog.SetScriptCatalog({{"slus-00422.bin.temp.emi.0.dialogue.0", "Y{END}"}});
    bof3::ConnectText(&disc, {"SLUS-00422", files}, &layer_api);
    layer.rendered.clear();
    CHECK((draw() == 1 && layer.rendered == "Y"));
    bof3::TextTransfer(0x80010000U, 7, 1, 0);
    bof3::ConnectText(&disc, {"SLUS-00422", files}, &layer_api);
    CHECK(draw() == 0);
    bof3::ConnectText(nullptr, {}, nullptr);
    CHECK(bof3::ActiveTextContentRevision() == 0U);
}

void CheckFixedHooks(bof3::TextRuntime& live, const Layer& layer, const std::uint8_t* name,
                     const std::uint8_t* guest)
{
    live.Layout().SetActiveBox(8, 56);
    bof3::HookSystem::SetTextPresentation(&live);
    CHECK(Port_HookEvent(HOOK_TEXT_GET, name, HOOK_TEXT_FIXED, 1, 0, 41) == 0);
    CHECK(live.CellAt(guest) == nullptr);
    CHECK(Port_HookEvent(HOOK_TEXT_GET, guest, HOOK_TEXT_FIXED, 1, 1, 41) == 0);
    CHECK(Port_HookValue(HOOK_TEXT_ADVANCE, 8, 'A', HOOK_TEXT_NORMAL, name) == 12);
    CHECK(Port_HookValue(HOOK_TEXT_ADVANCE, 8, 'B', HOOK_TEXT_NORMAL, name + 1) == 0);
    CHECK(Port_HookValue(HOOK_TEXT_WRAP, 0, 56, 16, 8, HOOK_TEXT_NORMAL, name) == 1);
    CHECK(Port_HookValue(HOOK_TEXT_WRAP, 0, 52, 16, 8, HOOK_TEXT_NORMAL, name) == 0);
    CHECK(Port_HookEvent(HOOK_TEXT_DRAW, 8, 16, 'A', HOOK_TEXT_NORMAL, 3, name, 7) == 1);
    CHECK(Port_HookEvent(HOOK_TEXT_DRAW, 8, 16, 'B', HOOK_TEXT_NORMAL, 3, name + 1, 7) == 1);
    CHECK(layer.rendered == "界");
    bof3::HookSystem::SetVanillaMode(true);
    CHECK(Port_HookValue(HOOK_TEXT_ADVANCE, 8, 'A', HOOK_TEXT_NORMAL, name) == 8);
    CHECK(Port_HookEvent(HOOK_TEXT_DRAW, 8, 16, 'A', HOOK_TEXT_NORMAL, 3, name, 7) == 0);
    bof3::HookSystem::SetVanillaMode(false);
    bof3::HookSystem::SetTextPresentation(nullptr);
    CHECK(Port_HookValue(HOOK_TEXT_ADVANCE, 8, 'A', HOOK_TEXT_NORMAL, name) == 8);
    CHECK(Port_HookEvent(HOOK_TEXT_DRAW, 8, 16, 'A', HOOK_TEXT_NORMAL, 3, name, 7) == 0);
}

std::vector<std::uint8_t> GameNameArchive(const bof3::RegionTextLayout& layout, std::uint32_t base)
{
    std::size_t size = 0;
    for (const auto& fields : layout.game_name_tables)
    {
        size = std::max(size, fields.offset + fields.count * fields.stride);
    }
    std::vector<std::uint8_t> archive(size);
    archive[0] = 1;
    std::ranges::copy(std::string_view("MATH_TBL"), archive.begin() + 8);
    core::endian::WriteLe32(archive.data() + 16,
                            static_cast<std::uint32_t>(size - psx::kSectorSize));
    core::endian::WriteLe32(archive.data() + 20, base);
    return archive;
}

void CheckNameSources(bof3::TextRuntime& live, std::array<std::uint8_t, 12>& row,
                      const std::uint8_t* guest)
{
    const auto* name = row.data();
    const auto* first = live.CellAt(name);
    CHECK((first && first->text == "X"));
    CHECK(live.CellAt(guest) == first);
    const auto* second = live.CellAt(name + 1);
    CHECK((second && second->text == "Y"));
    const auto copy = row;
    CHECK(live.CellAt(copy.data()) == nullptr);
    row[2] = 'D';
    CHECK(live.CellAt(name + 1) == nullptr);
    CHECK(live.CellAt(name) == nullptr);
    CHECK(live.CellAt(guest) == first);
    row = copy;
}

TEST_CASE("Fixed menu names share guest and native selection until their source changes")
{
    const auto* layout = bof3::FindRegionTextLayout(bof3::kDefaultTextRegionSerial);
    CHECK(layout != nullptr);
    if (layout == nullptr)
    {
        return;
    }
    constexpr std::uint32_t kBase = 0x80195800U;
    constexpr std::size_t kSector = psx::kSectorSize;
    const auto fields =
        std::ranges::find(layout->game_name_tables, "weapons", &bof3::FixedFieldLayout::id);
    CHECK(fields != layout->game_name_tables.end());
    if (fields == layout->game_name_tables.end())
    {
        return;
    }
    auto archive = GameNameArchive(*layout, kBase);
    static std::array<std::array<std::uint8_t, 12>, 2> native{};
    const auto rows = [](std::string_view table)
    {
        return table == "weapons" ? bof3::TextNameRows{native.data(), native.size(),
                                                       sizeof(native[0]), sizeof(native[0]), 1}
                                  : bof3::TextNameRows{};
    };
    const auto slot = fields->offset + fields->stride;
    native[1] = {'A', 'B', 'C', 0};
    std::ranges::copy(native[1], archive.data() + slot);
    const auto address = kBase + static_cast<std::uint32_t>(slot - kSector);
    auto* guest = psx::HostPointer(address);
    CHECK(guest != nullptr);
    if (guest == nullptr)
    {
        return;
    }
    std::array<std::uint8_t, sizeof(native[1])> previous{};
    std::ranges::copy_n(guest, previous.size(), previous.begin());
    std::ranges::copy(native[1], guest);
    Layer layer;
    layer.catalog.SetScriptCatalog({{"game.weapon.1", "XYZ"}});
    auto api = runtime::MakeTextOutputApi(layer);
    bof3::TextRuntime live(api);
    live.Load(layout->game_archive, archive, 0, rows);
    const auto* name = native[1].data();
    CheckNameSources(live, native[1], guest);

    layer.catalog.SetScriptCatalog({{"game.weapon.1", "界"}});
    layer.cluster = {std::string_view{"界"}.size(), 12, false};
    live.Load(layout->game_archive, archive, 0, rows);
    CheckFixedHooks(live, layer, name, guest);

    live.Forget(address + 1U, 1U);
    CHECK(live.CellAt(name) == nullptr);
    CHECK(live.CellAt(guest) == nullptr);
    std::ranges::copy(previous, guest);
}

TEST_CASE("Dialogue slots share an address and keep their own text across live changes")
{
    constexpr auto kBase = 0x80010000U;
    constexpr std::array<std::uint8_t, 7> kPayload{4, 0, 4, 0, 'X', 0xff, 0};
    Disc disc;
    auto& bytes = disc.bytes;
    bytes[0] = 1;
    std::ranges::copy(std::string_view("MATH_TBL"), bytes.begin() + 8);
    bytes[16] = static_cast<std::uint8_t>(kPayload.size());
    core::endian::WriteLe32(bytes.data() + 20, kBase);
    std::ranges::copy(kPayload, bytes.begin() + psx::kSectorSize);
    auto* ram = psx::HostPointer(kBase);
    CHECK(ram != nullptr);
    std::ranges::copy(kPayload, ram);
    const auto* source = ram + 4;
    TestSelection(disc, source);
    Layer output;
    output.catalog.SetScriptCatalog({{"slus-00422.bin.temp.emi.0.dialogue.0", "PQ{END}"},
                                     {"slus-00422.bin.temp.emi.0.dialogue.1", "Z{END}"}});
    auto api = output.Api();
    bof3::TextRuntime runtime(api);
    runtime.Load("BIN/TEMP.EMI", bytes, 0);
    bof3::HookSystem::SetTextPresentation(&runtime);
    CHECK(Port_HookValue(HOOK_TEXT_ADVANCE, 8, 'X', HOOK_TEXT_NORMAL, source) == 6);
    CHECK(Port_HookEvent(HOOK_TEXT_GET, source, HOOK_TEXT_DIALOGUE, 0, 1, 41) == 0);
    // Box-aware dialogue bounds use the 192-unit row model instead of hardcoded 320.
    CHECK(runtime.Right(176, HOOK_TEXT_NORMAL) ==
          bof3::TextBoxMetrics::kDialogueLeftMargin + bof3::TextBoxMetrics::kDialogueRowWidth);
    CHECK(Port_HookValue(HOOK_TEXT_WRAP, 0, 212, 176, 24, HOOK_TEXT_NORMAL, source) == 1);
    CHECK(Port_HookValue(HOOK_TEXT_WRAP, 0, 100, 176, 24, HOOK_TEXT_NORMAL, source) == 0);
    CHECK(Port_HookValue(HOOK_TEXT_ADVANCE, 8, 255, HOOK_TEXT_NORMAL, source + 1) == 0);
    CHECK(Port_HookEvent(HOOK_TEXT_DRAW, 8, 16, 'X', HOOK_TEXT_NORMAL, 3, source, 7) == 1);
    CHECK(output.rendered == "Z");
    CHECK(std::equal(kPayload.begin(), kPayload.end(), ram));
    ram[4] = 'Y';
    CHECK(Port_HookValue(HOOK_TEXT_ADVANCE, 8, 'Y', HOOK_TEXT_NORMAL, source) == 8);
    ram[4] = 'X';
    runtime.Forget(kBase, kPayload.size());
    CHECK(Port_HookValue(HOOK_TEXT_ADVANCE, 8, 'X', HOOK_TEXT_NORMAL, source) == 8);
    bof3::HookSystem::SetTextPresentation(nullptr);
}

}

TEST_CASE("Gameplay hooks keep their arguments when text presentation is detached")
{
    bof3::HookSystem::BindSlot(
        bof3::HookSlot::Gameplay,
        [](int id, std::int64_t value, std::va_list args)
        {
            CHECK(id == HOOK_REWARD_EXP);
            return value + va_arg(args, int);
        },
        [](int id, std::va_list args)
        {
            CHECK(id == HOOK_FIELD_STEP);
            return va_arg(args, int);
        });
    CHECK(Port_HookValue(HOOK_REWARD_EXP, 4, 5) == 9);
    CHECK(Port_HookEvent(HOOK_FIELD_STEP, 6) == 6);
    bof3::HookSystem::UnbindSlot(bof3::HookSlot::Gameplay);
}
