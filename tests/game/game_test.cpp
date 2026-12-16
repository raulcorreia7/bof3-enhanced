#include "console/cdrom/disc.h"
#include "game/camera_history.h"
#include "game/descriptor.h"
#include "game/emi.h"
#include "game/field_camera.h"
#include "game/native_runtime.h"
#include "game/ui_skin.h"

#include "base/endian.h"
#include "runtime/game.h"
#include "runtime/images.h"
#include "runtime/overlay_registry.h"
#include "runtime/ui_skin.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#define CHECK(expr) ::bof3::test::Check((expr), #expr, __FILE__, __LINE__)

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    extern const std::uint32_t g_EmiSlotLbas[2] = {10, 20};

    void SYS_Main(void) {}
#ifdef PORT_SYMBOL_DB
    int SymbolDbTest(void);
#endif
}

// NOLINTEND(readability-identifier-naming)

namespace game
{
std::span<const machine::ProgramImage> NativeProgramImages()
{
    return {};
}

std::span<const machine::StateRegion> NativeStateRegions()
{
    return {};
}

std::span<const machine::StatePointerSpan> NativePointerSpans()
{
    return {};
}

machine::OverlayRegistry::SlotHooks NativeSlotHooks()
{
    return {};
}

std::uint32_t* NativeEmiStepPtr()
{
    static std::uint32_t s_step = 0U;
    return &s_step;
}

int NativeEmiImageIndex(int, int)
{
    return -1;
}

void NativeResetAll() {}
} // namespace game

namespace bof3::test
{
inline int g_failures = 0;

inline void Check(bool ok, const char* what, const char* file, int line)
{
    if (!ok)
    {
        std::fprintf(stderr, "%s:%d: FAILED: %s\n", file, line, what);
        ++g_failures;
    }
}

std::vector<std::uint8_t> MakeSyntheticFirstEmi()
{
    constexpr std::uint32_t kSec = 0x800U;
    constexpr std::uint32_t kFontSecs = 16U;
    constexpr std::uint32_t kFrameSecs = 16U;
    constexpr std::uint32_t kTotalSecs = 1U + kFontSecs + kFrameSecs + 2U;
    std::vector<std::uint8_t> buf(static_cast<std::size_t>(kTotalSecs) * kSec, 0U);
    core::WriteInt<std::uint32_t, false>(buf.data(), 4U);
    std::memcpy(buf.data() + 8U, "MATH_TBL", 8U);
    auto write_toc = [&](std::size_t idx, std::uint32_t sz, std::uint32_t arg, std::uint16_t type)
    {
        std::uint8_t* p = buf.data() + (idx * 16U);
        core::WriteInt<std::uint32_t, false>(p, sz);
        core::WriteInt<std::uint32_t, false>(p + 4U, arg);
        core::WriteInt<std::uint16_t, false>(p + 12U, type);
    };
    write_toc(1U, kFontSecs * kSec, 0x1E000200U, 3U);
    write_toc(2U, kFrameSecs * kSec, 0x1C080200U, 3U);
    write_toc(3U, 512U, 0x80033800U, 0U);
    write_toc(4U, 512U, 0x80033A00U, 0U);
    // Fill font & frame pixels with nibble 1 and palettes with bright PS1 BGR555 gold.
    std::memset(buf.data() + kSec, 0x11, static_cast<std::size_t>(kFontSecs + kFrameSecs) * kSec);
    const std::size_t clut_off = static_cast<std::size_t>(1U + kFontSecs + kFrameSecs) * kSec;
    for (std::size_t i = 0U; i < 256U; ++i)
    {
        core::WriteInt<std::uint16_t, false>(buf.data() + clut_off + (i * 2U), 0x7FFFU);
        core::WriteInt<std::uint16_t, false>(buf.data() + clut_off + kSec + (i * 2U), 0x421FU);
    }
    return buf;
}

void CheckRetailArchive(psx::IDiscSource& disc)
{
    constexpr std::string_view kPath = "BIN/ETC/START.EMI";
    constexpr std::size_t kDataOffset = 24U;
    const auto file = disc.Find(kPath);
    const auto bytes = disc.ReadFile(kPath);
    CHECK(file && bytes && file->size == bytes->size());
    if (!file || !bytes || file->size != bytes->size())
    {
        return;
    }
    std::vector<game::EmiTocEntry> entries;
    CHECK(game::ParseEmiToc(*bytes, entries));
    std::array<std::uint8_t, psx::kRawSectorSize> raw{};
    std::array<std::uint8_t, psx::kRawSectorSize> scratch{};
    for (std::uint32_t i = 0; i < file->size / psx::kSectorSize; ++i)
    {
        const auto offset = static_cast<std::size_t>(i) * psx::kSectorSize;
        const auto lba = file->lba + i;
        CHECK(disc.ReadSector(lba, raw.data()));
        CHECK(std::ranges::equal(disc.SectorView(lba, scratch), raw));
        CHECK(std::ranges::equal(std::span(*bytes).subspan(offset, psx::kSectorSize),
                                 std::span(raw).subspan(kDataOffset, psx::kSectorSize)));
    }
}

void CheckRealDiscSkin(const char* disc_env)
{
    auto disc = psx::OpenCueImage(disc_env);
    CHECK(disc != nullptr);
    if (disc == nullptr)
    {
        return;
    }
    CheckRetailArchive(*disc);
    machine::BakedUiSkin real_skin;
    CHECK(game::Bof3UiSkinProvider().Bake(*disc, real_skin));
    CHECK(real_skin.Valid());
    CHECK(real_skin.window_frame.Valid());
    CHECK(real_skin.scrollbar_thumb.Valid());
    CHECK(real_skin.cursor_alt.Valid());
    CHECK(real_skin.icons8[0].Valid());
    CHECK(real_skin.icons16[0].Valid());
    CHECK(real_skin.font_symbols[0].Valid());
    CHECK(real_skin.font_ascii[static_cast<std::size_t>('(') - machine::kSkinAsciiStart].ink_w >
          0U);
    CHECK(real_skin.font_ascii[static_cast<std::size_t>(':') - machine::kSkinAsciiStart].ink_w >
          0U);
    CHECK(real_skin.SfxBytes() > 0U);
    for (const machine::SkinSfxClip& clip : real_skin.sfx)
    {
        CHECK(clip.Valid());
    }
    const std::size_t border_px = ((3U * static_cast<std::size_t>(real_skin.width)) + 6U) * 4U;
    CHECK(real_skin.rgba[border_px + 3U] == 255U);
    const std::size_t center_px = ((12U * static_cast<std::size_t>(real_skin.width)) + 14U) * 4U;
    CHECK(real_skin.rgba[center_px + 3U] == 0U);
}

void TestEmiAssets()
{
    auto emi = MakeSyntheticFirstEmi();
    std::uint32_t offset = 0;
    std::uint32_t size = 0;
    const auto resolve = [&](std::size_t slot)
    { return game::ResolveEmiAsset("BIN/TEST.EMI", slot, emi, offset, size); };
    CHECK(resolve(0) && offset == psx::kSectorSize);
    const auto second = offset + size;
    CHECK(resolve(1) && offset == second);
    CHECK(!resolve(2) && !resolve(4));
    CHECK(!game::ResolveEmiAsset("BIN/TEST.STR", 0, emi, offset, size));

    constexpr std::size_t kRowBytes = 16;
    constexpr std::size_t kType = 12;
    constexpr std::size_t kBank = 4;
    constexpr std::size_t kHeader = 3 * kRowBytes;
    constexpr std::size_t kBody = 4 * kRowBytes;
    emi[kHeader + kType] = 6;
    emi[kBody + kType] = 7;
    std::memcpy(emi.data() + offset + size, "pBAV", 4);
    CHECK(!resolve(2) && !resolve(3));
    core::WriteInt<std::uint32_t, false>(emi.data() + kHeader + kBank, 0U);
    core::WriteInt<std::uint32_t, false>(emi.data() + kBody + kBank, 0U);
    CHECK(resolve(3) && size == 512U);
}

void TestVirtualEmi()
{
    const auto emi = MakeSyntheticFirstEmi();
    const std::vector<std::uint8_t> grown_entry0(psx::kSectorSize + 128U, 0x5AU);
    const std::vector<std::uint8_t> patched_entry2(64U, 0xA5U);
    const std::array<game::EmiEntryReplacement, 2> overrides = {
        {
            {.entry = 0U, .bytes = grown_entry0},
            {.entry = 2U, .bytes = patched_entry2},
        },
    };
    std::vector<std::uint8_t> vemi;
    std::string vemi_error;
    const game::EMI retail(emi);
    game::VEMI virtual_archive;
    CHECK(virtual_archive.Build(retail, overrides, vemi_error));
    const game::IEMI& archive = virtual_archive;
    CHECK(std::ranges::equal(archive.Payload(0), grown_entry0));
    CHECK(std::ranges::equal(archive.Payload(1), retail.Payload(1)));
    CHECK(archive.Payload(4).empty());
    CHECK(archive.Toc().size() == 4U && archive.Toc()[1].data_offset == 3U * psx::kSectorSize);
    CHECK(game::BuildVirtualEmi(emi, overrides, vemi, vemi_error));
    CHECK(std::ranges::equal(archive.Bytes(), vemi));
    CHECK(vemi_error.empty());
    std::vector<game::EmiTocEntry> vemi_toc;
    CHECK(game::ParseEmiToc(vemi, vemi_toc));
    CHECK(vemi_toc.size() == 4U);
    if (vemi_toc.size() != 4U)
    {
        return;
    }
    CHECK(vemi_toc[0].size == grown_entry0.size());
    CHECK(vemi_toc[0].data_offset == psx::kSectorSize);
    CHECK(vemi_toc[1].data_offset == 3U * psx::kSectorSize);
    CHECK(vemi_toc[2].size == patched_entry2.size());
    CHECK(vemi[vemi_toc[0].data_offset] == 0x5AU);
    CHECK(vemi[vemi_toc[2].data_offset] == 0xA5U);
}

void TestEmiRanges()
{
    auto emi = MakeSyntheticFirstEmi();
    constexpr std::size_t kLastEntrySize = 512U;
    const auto truncated =
        std::span(emi).first(emi.size() - psx::kSectorSize + kLastEntrySize - 1U);
    std::vector<game::EmiTocEntry> entries;
    CHECK(game::ParseEmiToc(emi, entries));
    CHECK(!game::ParseEmiToc(truncated, entries) && entries.empty());

    constexpr std::size_t kFirstSize = 16U;
    constexpr std::uint32_t kNextSector = 3U;
    core::WriteInt<std::uint32_t, false>(emi.data() + kFirstSize, psx::kSectorSize + 1U);
    CHECK(game::ParseEmiToc(emi, entries));
    CHECK(entries.size() > 1U && entries[1].data_offset == kNextSector * psx::kSectorSize);
    core::WriteInt<std::uint32_t, false>(emi.data() + kFirstSize,
                                         std::numeric_limits<std::uint32_t>::max());
    CHECK(!game::ParseEmiToc(emi, entries) && entries.empty());
}

void TestFieldCameraSampling()
{
    CameraHistory history;
    CHECK(!history.At(10));
    Bof3FieldCamera a{};
    a.frame = 1U;
    a.yaw = 4094;
    a.pitch = 2;
    a.x = -12;
    a.y = 100U;
    history.Record({a, 10U});
    auto b = a;
    b.frame = 2U;
    b.yaw = 2;
    b.pitch = 4094;
    b.x = 8;
    b.y = 80U;
    b.offset_z = -4;
    history.Record({b, 12U});
    CHECK(history.HasPair());
    const auto first = history.At(10U);
    const auto last = history.At(12U);
    CHECK(first && last && first->yaw == a.yaw && last->yaw == b.yaw);
    const auto mid = history.At(11U);
    CHECK(mid && mid->yaw == 0 && mid->pitch == 0 && mid->offset_z == -2);
    CHECK(mid && mid->x == -2 && mid->y == 90U);
    b.x = 5000;
    const auto saved = history.At(12U);
    CHECK(saved && saved->x == 8);
    history.Reset();
    CHECK(!history.HasPair() && !history.At(11U));
}

void TestFieldCameraCuts()
{
    const auto cut = [](Bof3FieldCamera next, std::uint64_t tick)
    {
        CameraHistory history;
        history.Record({{}, 10U});
        history.Record({next, tick});
        CHECK(!history.HasPair());
        const auto current = history.At(11U);
        CHECK(current && current->frame == next.frame);
    };
    Bof3FieldCamera next{};
    next.frame = 1U;
    cut(next, 10U);
    cut(next, 9U);
    cut(next, 13U);
    next.frame = 3U;
    cut(next, 12U);
    next.frame = 1U;
    next.area = 1;
    cut(next, 12U);
    next.area = 0;
    next.scene = 1;
    cut(next, 12U);
    next.scene = 0;
    next.yaw = 2048;
    cut(next, 12U);
    next.yaw = 0;
    next.x = 1024;
    cut(next, 12U);
}

void TestFontCorners()
{
    auto emi = MakeSyntheticFirstEmi();
    constexpr std::size_t kFirstDigit = (5U * psx::kSectorSize) + (8U * 64U);
    constexpr std::size_t kPalette = 33UZ * psx::kSectorSize;
    core::WriteLe16(emi.data() + kPalette, 0U);
    emi[kFirstDigit] = 0x01;
    emi[kFirstDigit + 64U] = 0x10;
    machine::BakedUiSkin skin;
    if (!game::BakeFirstEmiSkin(emi, skin))
    {
        CHECK(false);
        return;
    }
    const auto& digit = skin.font_ascii[static_cast<std::size_t>('0') - machine::kSkinAsciiStart];
    const auto x = static_cast<int>(digit.uv.u0 * static_cast<float>(skin.width));
    const auto y = static_cast<int>(digit.uv.v0 * static_cast<float>(skin.height));
    const auto alpha = [&](int dx, int dy)
    {
        const auto pixel =
            (static_cast<std::size_t>(y + dy) * static_cast<std::size_t>(skin.width)) +
            static_cast<std::size_t>(x + dx);
        return skin.rgba[(pixel * 4U) + 3U];
    };
    CHECK(digit.advance >= 7U && digit.advance <= 8U);
    CHECK(alpha(2, 2) == 0U);
    CHECK(alpha(3, 2) > 0U);
    CHECK(alpha(2, 3) > 0U);
    CHECK(alpha(3, 3) > 0U);
}

void TestEmiSkinBaker()
{
    TestEmiRanges();
    TestEmiAssets();
    const std::vector<std::uint8_t> emi = MakeSyntheticFirstEmi();
    std::vector<game::EmiTocEntry> entries;
    CHECK(game::ParseEmiToc(emi, entries));
    CHECK(entries.size() == 4U);
    machine::BakedUiSkin skin;
    CHECK(game::BakeFirstEmiSkin(emi, skin));
    CHECK(skin.Valid());
    CHECK(skin.panel_tile.Valid());
    CHECK(skin.cursor.Valid());
    CHECK(skin.ps_buttons[0].Valid());
    CHECK(skin.source_hash != 0U);
    for (const auto& glyph : skin.font_ascii)
    {
        if (!glyph.Valid())
        {
            CHECK(glyph.advance == 0U && glyph.ink_w == 0U);
            continue;
        }
        CHECK(glyph.uv.width == 16 && glyph.uv.height == 24);
        CHECK(glyph.advance <= 8U && glyph.ink_w <= 8U);
        CHECK(glyph.uv.u0 >= 0.0F && glyph.uv.u1 <= 1.0F);
        CHECK(glyph.uv.v0 >= 0.0F && glyph.uv.v1 <= 1.0F);
    }
    CHECK(!skin.font_ascii[static_cast<std::size_t>('~') - machine::kSkinAsciiStart].Valid());
    std::vector<std::uint8_t> bad = emi;
    CHECK(bad.size() > 8U);
    if (bad.size() > 8U)
    {
        bad[8] = 'X';
        machine::BakedUiSkin bad_skin;
        CHECK(!game::BakeFirstEmiSkin(bad, bad_skin));
        machine::BakedUiSkin fallback;
        CHECK(game::BakeBof3UiSkin(emi, bad, fallback));
        CHECK(fallback.rgba == skin.rgba);
        CHECK(!fallback.window_frame.Valid());
    }
    if (const char* disc_env = std::getenv("BOF3_DISC"); disc_env != nullptr && disc_env[0] != '\0')
    {
        CheckRealDiscSkin(disc_env);
    }
}

void TestAppendedResidentState()
{
    std::array<std::uint8_t, 4> native{};
    std::array<std::uint8_t, 2> first{};
    std::array<std::uint8_t, 8> second{};
    const std::array<machine::StateRegion, 1> base = {{{.ptr = native.data(), .size = 4U}}};
    machine::Game game{};
    game.resident_state = base;
    const machine::StateRegion one{.ptr = first.data(), .size = first.size()};
    game::AppendResidentState(game, {&one, 1U});
    const machine::StateRegion two{.ptr = second.data(), .size = second.size()};
    game::AppendResidentState(game, {&two, 1U});
    CHECK(game.resident_state.size() == 3U);
    if (game.resident_state.size() == 3U)
    {
        CHECK(game.resident_state[0].ptr == native.data());
        CHECK(game.resident_state[1].ptr == first.data());
        CHECK(game.resident_state[2].ptr == second.data());
        CHECK(game.resident_state[2].size == second.size());
    }
}

void TestOverlayEmiProvenanceAndHooks()
{
    class Disc final : public psx::IDiscSource
    {
    public:
        std::optional<psx::DiscFile> Find(std::string_view /*path*/) override
        {
            return std::nullopt;
        }

        bool ReadSector(std::uint32_t /*lba*/, std::uint8_t* /*raw*/) override { return false; }

        [[nodiscard]] std::string Describe() const override { return "EMI fixture"; }
    };

    const std::array<machine::ProgramImage, 3> imgs{{
        {.name = "exe"},
        {.name = "ov0",
         .destination = 0x801F0000U,
         .first_word = 0x1111U,
         .code_begin = 0x801F0000U,
         .code_end = 0x801F1000U,
         .emi_slot = 77,
         .emi_entry = 0},
        {.name = "ov1",
         .destination = 0x801F0000U,
         .first_word = 0x2222U,
         .code_begin = 0x801F0000U,
         .code_end = 0x801F1000U,
         .emi_slot = 77,
         .emi_entry = 1},
    }};
    machine::OverlayRegistry reg(imgs);

    Disc disc;
    std::uint32_t step = 0;
    game::EmiLoader loader;
    game::EmiLoader* previous = game::EmiLoader::Active();
    const game::EmiLoaderBindings bindings{
        .exe_image_name = "exe",
        .step = &step,
        .find_emi_image = [](int slot, int entry) { return slot == 77 && entry == 3 ? 1 : -1; },
    };
    CHECK(loader.Install(reg, disc, bindings));
    loader.OnNextEntry(77, 3);
    loader.OnLoadEntry(0x801F0000U, 0x1111U, 0x800U);
    CHECK(!reg.IsInstalled(*reg.Named("ov0")));
    loader.OnNextEntry(77, 4);
    loader.OnLoadEntry(0x801F0000U, 0x1111U, 0x1000U);
    step = 1;
    loader.OnLoadEntry(0x801F0800U, 0x1111U, 0x800U);
    CHECK(std::ranges::find(reg.Installed(), reg.Named("ov0")) != reg.Installed().end());
    CHECK(std::ranges::find(reg.Installed(), reg.Named("ov1")) == reg.Installed().end());
    game::EmiLoader::SetActive(previous);
}

} // namespace bof3::test

int main()
{
    bof3::test::TestAppendedResidentState();
    bof3::test::TestOverlayEmiProvenanceAndHooks();
    bof3::test::TestVirtualEmi();
    bof3::test::TestFieldCameraSampling();
    bof3::test::TestFieldCameraCuts();
    bof3::test::TestFontCorners();
    bof3::test::TestEmiSkinBaker();
#ifdef PORT_SYMBOL_DB
    CHECK(SymbolDbTest() == 0);
#endif
    if (bof3::test::g_failures != 0)
    {
        return 1;
    }
    std::printf("game tests: all passed\n");
    return 0;
}
