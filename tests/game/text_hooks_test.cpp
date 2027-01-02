#include "compat/psx/bus/address_space.h"
#include "compat/psx/cdrom/disc.h"
#include "compat/psx/cdrom/disc_catalog.h"
#include "engine/core/math/endian.h"
#include "games/bof3/hooks.h"
#include "games/bof3/text/text_provider.h"
#include "games/bof3/text/text_runtime.h"
#include "games/bof3/text/text_service.h"
#include "games/bof3/text_presentation.h"
#include "sdk/runtime/text_output.h"

#include <algorithm>
#include <array>
#include <cstdarg>
#include <cstdint>
#include <doctest.h>
#include <hooks/mods.h>
#include <optional>
#include <span>
#include <string>
#include <string_view>

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    std::int64_t Port_HookValue(int id, std::int64_t value, ...);
    int Port_HookEvent(int id, ...);
}

// NOLINTEND(readability-identifier-naming)

namespace
{
constexpr std::array<std::uint8_t, 3> kMessage{'X', 0xff, 0};

class Output final : public runtime::TextOutput
{
public:
    [[nodiscard]] bool Contains(std::string_view /*prefix*/) const override { return true; }

    [[nodiscard]] std::string_view Lookup(std::string_view key) const override
    {
        CHECK(key.starts_with("slus-00422.bin.temp.emi.0.dialogue."));
        return key == "slus-00422.bin.temp.emi.0.dialogue.0" ? "PQ{END}" : "Z{END}";
    }

    [[nodiscard]] runtime::TextCluster MeasureNext(std::string_view /*text*/) const override
    {
        return {1, 6, false};
    }

    bool Draw(std::string_view text, int /*x*/, int /*y*/, int /*width*/, int /*height*/,
              int palette = 0) override
    {
        CHECK((text == "Z" && palette == 3));
        return true;
    }
};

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
    std::string_view localized;
    std::string rendered;
    bool outline = false;

    [[nodiscard]] bool HasOutline() const override { return outline; }

    [[nodiscard]] bool Contains(std::string_view prefix) const override
    {
        return !localized.empty() &&
               std::string_view("slus-00422.bin.temp.emi.0.dialogue.0").starts_with(prefix);
    }

    [[nodiscard]] std::string_view Lookup(std::string_view key) const override
    {
        return key == "slus-00422.bin.temp.emi.0.dialogue.0" ? localized : std::string_view{};
    }

    [[nodiscard]] runtime::TextCluster MeasureNext(std::string_view /*text*/) const override
    {
        return {1, 6, false};
    }

    bool Draw(std::string_view text, int x, int y, int width, int height, int palette = 0) override
    {
        CHECK((x == 8 && y == 16 && width == (outline ? 8 : 6) && height == 12 && palette == 3));
        rendered += text;
        return true;
    }
};

void TestSelection(Disc& disc, const std::uint8_t* source)
{
    const std::array files{
        psx::DiscCatalogEntry{"BIN/TEMP.EMI", 0, psx::kSectorSize * 2, {}, false}};
    Layer layer;
    const runtime::TextOutputApi layer_api = runtime::MakeTextOutputApi(layer);
    const auto draw = [source]()
    { return Port_HookEvent(HOOK_TEXT_DRAW, 8, 16, 'X', HOOK_TEXT_NORMAL, 3, source, 7); };
    bof3::ConnectText(&disc, {"SLUS-00422", files}, &layer_api);
    bof3::TextTransfer(0x80010000U, 7, 0, 0);
    CHECK(draw() == 0);
    layer.outline = true;
    CHECK(bof3::HasText(&layer_api));
    bof3::ConnectText(&disc, {"SLUS-00422", files}, &layer_api);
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
    layer.localized = "QP{END}";
    bof3::ConnectText(&disc, {"SLUS-00422", files}, &layer_api);
    const int reads_after_first = disc.sector_reads;
    CHECK(reads_after_first > 0);
    CHECK((draw() == 1 && layer.rendered == "Q"));

    // Live rebuild via ConnectText reuses cached EMI bytes without re-reading the disc.
    layer.localized = "R{END}";
    bof3::ConnectText(&disc, {"SLUS-00422", files}, &layer_api);
    CHECK(disc.sector_reads == reads_after_first);
    CHECK((draw() == 1 && layer.rendered == "QR"));

    // Live rebuild via content_revision updates translations without re-reading disc;
    // identical revision is a no-op.
    const auto rev_before = bof3::ActiveTextContentRevision();
    layer.localized = "T{END}";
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

    bof3::TextTransfer(0x80010000U, 7, 1, 0);
    CHECK(draw() == 0);
    bof3::ConnectText(nullptr, {}, nullptr);
    CHECK(bof3::ActiveTextContentRevision() == 0U);
}

void TestArchive()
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
    Output output;
    bof3::TextRuntime runtime(output);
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
    CHECK(std::equal(kPayload.begin(), kPayload.end(), ram));
    ram[4] = 'Y';
    CHECK(Port_HookValue(HOOK_TEXT_ADVANCE, 8, 'Y', HOOK_TEXT_NORMAL, source) == 8);
    ram[4] = 'X';
    runtime.Forget(kBase, kPayload.size());
    CHECK(Port_HookValue(HOOK_TEXT_ADVANCE, 8, 'X', HOOK_TEXT_NORMAL, source) == 8);
    bof3::HookSystem::SetTextPresentation(nullptr);
}

class Presentation final : public bof3::TextPresentation
{
public:
    bof3::TextCell cell{"界", 12, 12};
    int draws = 0;
    int observations = 0;

    void Observe(const std::uint8_t* source, bof3::TextRequest request) override
    {
        CHECK(source == kMessage.data());
        CHECK((request.family == HOOK_TEXT_SHARED && request.group == 2 && request.slot == 19 &&
               request.area == 41));
        ++observations;
    }

    const bof3::TextCell* Find(const std::uint8_t* source, int style) const override
    {
        CHECK(style == HOOK_TEXT_NORMAL);
        return source == kMessage.data() + 1 ? &cell : nullptr;
    }

    [[nodiscard]] int Right(int y, int style) const override
    {
        CHECK((y == 16 && style == HOOK_TEXT_NORMAL));
        return 64;
    }

    bool Draw(const bof3::TextCell& selected, bof3::TextPosition pos) override
    {
        CHECK((&selected == &cell && pos.x == 8 && pos.y == 16 && pos.glyph == 255));
        CHECK((pos.style == HOOK_TEXT_NORMAL && pos.palette == 3 && pos.layer == 7));
        ++draws;
        return true;
    }
};
}

TEST_CASE("text_hooks_test: archive selection, runtime, and presentation hooks")
{
    TestArchive();
    const auto* start = kMessage.data();
    const auto* space = start + 1;
    Presentation presentation;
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
    bof3::HookSystem::SetTextPresentation(&presentation);
    CHECK(Port_HookEvent(HOOK_TEXT_GET, start, HOOK_TEXT_SHARED, 2, 19, 41) == 0);
    CHECK(presentation.observations == 1);
    CHECK(Port_HookValue(HOOK_TEXT_ADVANCE, 8, 'X', HOOK_TEXT_NORMAL, start) == 8);
    CHECK(Port_HookValue(HOOK_TEXT_ADVANCE, 8, 255, HOOK_TEXT_NORMAL, space) == 12);
    CHECK(Port_HookValue(HOOK_TEXT_WRAP, 0, 56, 16, 8, HOOK_TEXT_NORMAL, space) == 1);
    CHECK(Port_HookValue(HOOK_TEXT_WRAP, 0, 52, 16, 8, HOOK_TEXT_NORMAL, space) == 0);
    CHECK(Port_HookEvent(HOOK_TEXT_DRAW, 8, 16, 255, HOOK_TEXT_NORMAL, 3, space, 7) == 1);
    presentation.cell = {};
    CHECK(Port_HookEvent(HOOK_TEXT_DRAW, 8, 16, 255, HOOK_TEXT_NORMAL, 3, space, 7) == 1);
    CHECK(presentation.draws == 1);
    // Vanilla mode bypasses text presentation overrides.
    presentation.cell = {"界", 12, 12};
    bof3::HookSystem::SetVanillaMode(true);
    CHECK(Port_HookValue(HOOK_TEXT_ADVANCE, 8, 255, HOOK_TEXT_NORMAL, space) == 8);
    CHECK(Port_HookEvent(HOOK_TEXT_DRAW, 8, 16, 255, HOOK_TEXT_NORMAL, 3, space, 7) == 0);
    bof3::HookSystem::SetVanillaMode(false);
    CHECK(Port_HookValue(HOOK_REWARD_EXP, 4, 5) == 9);
    CHECK(Port_HookEvent(HOOK_FIELD_STEP, 6) == 6);
    bof3::HookSystem::SetTextPresentation(nullptr);
    CHECK(Port_HookValue(HOOK_TEXT_ADVANCE, 8, 255, HOOK_TEXT_NORMAL, space) == 8);
    CHECK(Port_HookEvent(HOOK_TEXT_DRAW, 8, 16, 255, HOOK_TEXT_NORMAL, 3, space, 7) == 0);
    bof3::HookSystem::UnbindSlot(bof3::HookSlot::Gameplay);
}
