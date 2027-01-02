#include "game/descriptor.h"
#include "game/emi.h"
#include "game/field/camera_history.h"
#include "game/field/field_camera.h"
#include "game/native_runtime.h"
#include "game/ui_skin.h"

#include "engine/core/math/endian.h"
#include "engine/platform/os/os.h"
#include "psx/cdrom/disc.h"
#include "sdk/runtime/game.h"
#include "sdk/runtime/images.h"
#include "sdk/runtime/overlay_registry.h"
#include "sdk/runtime/ui_skin.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <doctest.h>
#include <limits>
#include <span>
#include <string>
#include <string_view>
#include <vector>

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

namespace bof3
{
std::span<const runtime::ProgramImage> NativeProgramImages()
{
    return {};
}

std::span<const runtime::StateRegion> NativeStateRegions()
{
    return {};
}

std::span<const runtime::StatePointerSpan> NativePointerSpans()
{
    return {};
}

runtime::OverlayRegistry::SlotHooks NativeSlotHooks()
{
    return {};
}

std::uint32_t* NativeEmiStepPtr()
{
    static std::uint32_t s_step = 0U;
    return &s_step;
}

void NativeResetAll() {}
} // namespace game

namespace bof3::test
{
std::vector<std::uint8_t> MakeSyntheticFirstEmi()
{
    constexpr std::uint32_t kSec = 0x800U;
    constexpr std::uint32_t kFontSecs = 16U;
    constexpr std::uint32_t kFrameSecs = 16U;
    constexpr std::uint32_t kTotalSecs = 1U + kFontSecs + kFrameSecs + 2U;
    std::vector<std::uint8_t> buf(static_cast<std::size_t>(kTotalSecs) * kSec, 0U);
    core::endian::WriteInt<std::uint32_t, false>(buf.data(), 4U);
    std::memcpy(buf.data() + 8U, "MATH_TBL", 8U);
    auto write_toc = [&](std::size_t idx, std::uint32_t sz, std::uint32_t arg, std::uint16_t type)
    {
        std::uint8_t* p = buf.data() + (idx * 16U);
        core::endian::WriteInt<std::uint32_t, false>(p, sz);
        core::endian::WriteInt<std::uint32_t, false>(p + 4U, arg);
        core::endian::WriteInt<std::uint16_t, false>(p + 12U, type);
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
        core::endian::WriteInt<std::uint16_t, false>(buf.data() + clut_off + (i * 2U), 0x7FFFU);
        core::endian::WriteInt<std::uint16_t, false>(buf.data() + clut_off + kSec + (i * 2U),
                                                     0x421FU);
    }
    return buf;
}

void CheckRetailArchive(psx::IDiscSource& disc)
{
    constexpr std::string_view kPath = "BIN/ETC/START.EMI";
    constexpr std::size_t kDataOffset = 24U;
    const auto file = disc.Find(kPath);
    const auto bytes = disc.ReadFile(kPath);
    CHECK((file && bytes && file->size == bytes->size()));
    if (!file || !bytes || file->size != bytes->size())
    {
        return;
    }
    std::vector<bof3::EmiTocEntry> entries;
    CHECK(bof3::ParseEmiToc(*bytes, entries));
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
    const runtime::AbiDiscReader disc_reader{
        .user = disc.get(),
        .read_file = [](void* user, const char* path, std::size_t path_len,
                        runtime::AbiBufferSink out) noexcept -> bool
        {
            auto* d = static_cast<psx::IDiscSource*>(user);
            if (d == nullptr || (path_len > 0U && path == nullptr))
            {
                return false;
            }
            const auto bytes = d->ReadFile(path != nullptr ? std::string_view(path, path_len)
                                                           : std::string_view{});
            return bytes.has_value() && out.Write(bytes->data(), bytes->size());
        },
    };
    const runtime::UISkinProviderApi& skin_api = bof3::UISkinProvider();
    runtime::BakedUISkin real_skin;
    CHECK(skin_api.bake != nullptr);
    CHECK(skin_api.bake(skin_api.ctx, disc_reader, runtime::MakeBakedSkinSink(real_skin)));
    CHECK(real_skin.Valid());
    CHECK(real_skin.window_frame.Valid());
    CHECK(real_skin.scrollbar_thumb.Valid());
    CHECK(real_skin.cursor_alt.Valid());
    CHECK(real_skin.icons8[0].Valid());
    CHECK(real_skin.icons16[0].Valid());
    CHECK(real_skin.font_symbols[0].Valid());
    CHECK(real_skin.font_ascii[static_cast<std::size_t>('(') - runtime::kSkinAsciiStart].ink_w >
          0U);
    CHECK(real_skin.font_ascii[static_cast<std::size_t>(':') - runtime::kSkinAsciiStart].ink_w >
          0U);
    CHECK(real_skin.SfxBytes() > 0U);
    for (const runtime::SkinSfxClip& clip : real_skin.sfx)
    {
        CHECK(clip.Valid());
    }
    const std::size_t border_px = ((3U * static_cast<std::size_t>(real_skin.width)) + 6U) * 4U;
    CHECK(real_skin.rgba[border_px + 3U] == 255U);
    const std::size_t center_px = ((12U * static_cast<std::size_t>(real_skin.width)) + 14U) * 4U;
    CHECK(real_skin.rgba[center_px + 3U] == 0U);
}

void TestSequenceAsset(std::vector<std::uint8_t> seq, std::uint32_t offset, std::size_t type_offset)
{
    std::uint32_t size = 0;
    seq[type_offset] = 10;
    std::memcpy(seq.data() + offset, "pQES", 4);
    CHECK(bof3::ResolveEmiAsset("BIN/TEST.EMI", 3, seq, offset, size));
    std::array<std::uint8_t, 6U + (4U * 17U)> original{};
    std::memcpy(original.data(), "pQES", 4);
    for (std::uint8_t i = 0; i < 4; i++)
    {
        const auto pos = 6U + (17U * i);
        original[pos + 1] = i;
        original[pos + 3] = 48;
        original[pos + 4] = 7;
        original[pos + 12] = 4;
        original[pos + 14] = 0xff;
        original[pos + 15] = 0x2f;
    }
    auto edit = original;
    edit[10] = 8;
    edit[61] = 9;
    CHECK(bof3::ValidateEmiAsset(original, edit));
    edit[10] = 0;
    CHECK(!bof3::ValidateEmiAsset(original, edit));
    edit[10] = 8;
    edit.back() = 1;
    CHECK(!bof3::ValidateEmiAsset(original, edit));
    CHECK(!bof3::ValidateEmiAsset(original, std::span(original).first(7)));
    original[18] = 255;
    CHECK(!bof3::ValidateEmiAsset(original, original));
}

void TestEmiAssets()
{
    auto emi = MakeSyntheticFirstEmi();
    std::uint32_t offset = 0;
    std::uint32_t size = 0;
    const auto resolve = [&](std::size_t slot)
    { return bof3::ResolveEmiAsset("BIN/TEST.EMI", slot, emi, offset, size); };
    CHECK((resolve(0) && offset == psx::kSectorSize));
    const auto second = offset + size;
    CHECK((resolve(1) && offset == second));
    CHECK((!resolve(2) && !resolve(4)));
    CHECK(!bof3::ResolveEmiAsset("BIN/TEST.STR", 0, emi, offset, size));

    constexpr std::size_t kRowBytes = 16;
    constexpr std::size_t kType = 12;
    constexpr std::size_t kBank = 4;
    constexpr std::size_t kHeader = 3 * kRowBytes;
    constexpr std::size_t kBody = 4 * kRowBytes;
    emi[kHeader + kType] = 6;
    emi[kBody + kType] = 7;
    std::memcpy(emi.data() + offset + size, "pBAV", 4);
    CHECK((!resolve(2) && !resolve(3)));
    core::endian::WriteInt<std::uint32_t, false>(emi.data() + kHeader + kBank, 0U);
    core::endian::WriteInt<std::uint32_t, false>(emi.data() + kBody + kBank, 0U);
    CHECK((resolve(3) && size == 512U));

    TestSequenceAsset(emi, offset, kBody + kType);

    // Variable-sized VEMI synthesis: grow entry 0 past one sector and replace a non-VRAM entry.
    const std::vector<std::uint8_t> grown_entry0(psx::kSectorSize + 128U, 0x5AU);
    const std::vector<std::uint8_t> patched_entry2(64U, 0xA5U);
    const std::array<bof3::EmiEntryReplacement, 2> overrides = {
        {
            {.entry = 0U, .bytes = grown_entry0},
            {.entry = 2U, .bytes = patched_entry2},
        },
    };
    std::vector<std::uint8_t> vemi;
    std::string vemi_error;
    CHECK(bof3::BuildVirtualEmi(emi, overrides, vemi, vemi_error));
    CHECK(vemi_error.empty());
    std::vector<bof3::EmiTocEntry> vemi_toc;
    CHECK(bof3::ParseEmiToc(vemi, vemi_toc));
    CHECK(vemi_toc.size() == 4U);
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
    std::vector<bof3::EmiTocEntry> entries;
    CHECK(bof3::ParseEmiToc(emi, entries));
    CHECK((!bof3::ParseEmiToc(truncated, entries) && entries.empty()));

    constexpr std::size_t kFirstSize = 16U;
    constexpr std::uint32_t kNextSector = 3U;
    core::endian::WriteInt<std::uint32_t, false>(emi.data() + kFirstSize, psx::kSectorSize + 1U);
    CHECK(bof3::ParseEmiToc(emi, entries));
    CHECK((entries.size() > 1U && entries[1].data_offset == kNextSector * psx::kSectorSize));
    core::endian::WriteInt<std::uint32_t, false>(emi.data() + kFirstSize,
                                                 std::numeric_limits<std::uint32_t>::max());
    CHECK((!bof3::ParseEmiToc(emi, entries) && entries.empty()));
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
    CHECK((first && last && first->yaw == a.yaw && last->yaw == b.yaw));
    const auto mid = history.At(11U);
    CHECK((mid && mid->yaw == 0 && mid->pitch == 0 && mid->offset_z == -2));
    CHECK((mid && mid->x == -2 && mid->y == 90U));
    b.x = 5000;
    const auto saved = history.At(12U);
    CHECK((saved && saved->x == 8));
    history.Reset();
    CHECK((!history.HasPair() && !history.At(11U)));
    CHECK(history.Epoch() == 2U);

    // R1 advances in 22-unit steps and returns to the 45 degree heading.
    // Starting, holding and releasing must each retain the two-VBlank cadence.
    constexpr std::int16_t kRestYaw = 512;
    constexpr int kLookStep = 22;
    Bof3FieldCamera pose{};
    pose.yaw = kRestYaw;
    std::uint64_t tick = 0;
    history.Record({pose, tick});
    for (const int step : {0, kLookStep, 0, -kLookStep, 0})
    {
        ++pose.frame;
        tick += 2U;
        pose.yaw = static_cast<std::int16_t>(pose.yaw + step);
        history.Record({pose, tick});
        const auto half = history.At(tick - 1U);
        CHECK((history.HasPair() && half && half->yaw == pose.yaw - step / 2));
    }
}

void TestFieldCameraCuts()
{
    const auto cut = [](Bof3FieldCamera next, std::uint64_t tick)
    {
        CameraHistory history;
        const std::uint64_t initial_epoch = history.Epoch();
        history.Record({{}, 10U});
        history.Record({next, tick});
        CHECK(!history.HasPair());
        CHECK(history.Epoch() == initial_epoch + 1U);
        const auto current = history.At(11U);
        CHECK((current && current->frame == next.frame));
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
    constexpr std::int16_t kEighthTurn = 512;
    next.yaw = kEighthTurn;
    cut(next, 12U);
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
    core::endian::WriteLe16(emi.data() + kPalette, 0U);
    emi[kFirstDigit] = 0x01;
    emi[kFirstDigit + 64U] = 0x10;
    runtime::BakedUISkin skin;
    if (!bof3::BakeFirstEmiSkin(emi, skin))
    {
        CHECK(false);
        return;
    }
    const auto& digit = skin.font_ascii[static_cast<std::size_t>('0') - runtime::kSkinAsciiStart];
    const auto x = static_cast<int>(digit.uv.u0 * static_cast<float>(skin.width));
    const auto y = static_cast<int>(digit.uv.v0 * static_cast<float>(skin.height));
    const auto alpha = [&](int dx, int dy)
    {
        const auto pixel =
            (static_cast<std::size_t>(y + dy) * static_cast<std::size_t>(skin.width)) +
            static_cast<std::size_t>(x + dx);
        return skin.rgba[(pixel * 4U) + 3U];
    };
    CHECK((digit.advance >= 7U && digit.advance <= 8U));
    CHECK(alpha(2, 2) == 0U);
    CHECK(alpha(3, 2) > 0U);
    CHECK(alpha(2, 3) > 0U);
    CHECK(alpha(3, 3) > 0U);
}

void TestSkinValidationGuards(const runtime::BakedUISkin& skin)
{
    CHECK(!runtime::CheckedSkinRgbaBytes(0, 64).has_value());
    CHECK(!runtime::CheckedSkinRgbaBytes(64, -1).has_value());
    CHECK(runtime::CheckedSkinRgbaBytes(64, 64) == 64U * 64U * 4U);
    runtime::BakedUISkin huge_dims = skin;
    huge_dims.width = std::numeric_limits<int>::max();
    huge_dims.height = std::numeric_limits<int>::max();
    CHECK(!huge_dims.Valid());
    runtime::BakedUISkin bad_rgba = skin;
    bad_rgba.rgba.pop_back();
    CHECK(!bad_rgba.Valid());
    bad_rgba.rgba.push_back(0U);
    bad_rgba.rgba.push_back(0U);
    CHECK(!bad_rgba.Valid());
    const runtime::SkinUvRect good_uv{0.0F, 0.0F, 0.5F, 0.5F, 8, 8};
    CHECK(good_uv.Valid());
    runtime::SkinUvRect bad_uv = good_uv;
    bad_uv.u0 = std::numeric_limits<float>::quiet_NaN();
    CHECK(!bad_uv.Valid());
    bad_uv = good_uv;
    bad_uv.u1 = std::numeric_limits<float>::infinity();
    CHECK(!bad_uv.Valid());
    bad_uv = good_uv;
    bad_uv.u0 = 0.75F;
    bad_uv.u1 = 0.25F;
    CHECK(!bad_uv.Valid());
    bad_uv = good_uv;
    bad_uv.v1 = 1.25F;
    CHECK(!bad_uv.Valid());
    runtime::SkinNineSlice bad_ns = skin.frame;
    bad_ns.inner_u0 = bad_ns.inner_u1 + 0.01F;
    CHECK(!bad_ns.Valid());
    bad_ns = skin.frame;
    bad_ns.border_l = -1.0F;
    CHECK(!bad_ns.Valid());
}

void TestEmiSkinBaker()
{
    const auto region = bof3::UISkinProvider().Regions();
    CHECK(region != nullptr);
    const auto cursor = region(runtime::SkinPart::Cursor, 0);
    CHECK((cursor.page == 15 && cursor.x == 204 && cursor.y == 156 && cursor.width == 24));
    CHECK(region(runtime::SkinPart::Icon8, 0).y == 248);
    CHECK(region(runtime::SkinPart::Icon16, 12).page == 30);
    CHECK(region(runtime::SkinPart::Letter, 'A' - runtime::kSkinAsciiStart).width == 8);
    TestEmiRanges();
    TestEmiAssets();
    const std::vector<std::uint8_t> emi = MakeSyntheticFirstEmi();
    std::vector<bof3::EmiTocEntry> entries;
    CHECK(bof3::ParseEmiToc(emi, entries));
    CHECK(entries.size() == 4U);
    runtime::BakedUISkin skin;
    CHECK(bof3::BakeFirstEmiSkin(emi, skin));
    CHECK(skin.Valid());
    CHECK(skin.panel_tile.Valid());
    CHECK(skin.cursor.Valid());
    CHECK(skin.ps_buttons[0].Valid());
    CHECK(skin.source_hash != 0U);
    TestSkinValidationGuards(skin);
    for (const auto& glyph : skin.font_ascii)
    {
        if (!glyph.Valid())
        {
            CHECK((glyph.advance == 0U && glyph.ink_w == 0U));
            continue;
        }
        CHECK((glyph.uv.width == 16 && glyph.uv.height == 24));
        CHECK((glyph.advance <= 8U && glyph.ink_w <= 8U));
        CHECK((glyph.uv.u0 >= 0.0F && glyph.uv.u1 <= 1.0F));
        CHECK((glyph.uv.v0 >= 0.0F && glyph.uv.v1 <= 1.0F));
    }
    CHECK(!skin.font_ascii[static_cast<std::size_t>('~') - runtime::kSkinAsciiStart].Valid());
    std::vector<std::uint8_t> bad = emi;
    CHECK(bad.size() > 8U);
    if (bad.size() > 8U)
    {
        bad[8] = 'X';
        runtime::BakedUISkin bad_skin;
        CHECK(!bof3::BakeFirstEmiSkin(bad, bad_skin));
        runtime::BakedUISkin fallback;
        CHECK(bof3::BakeUISkin(emi, bad, fallback));
        CHECK(fallback.rgba == skin.rgba);
        CHECK(!fallback.window_frame.Valid());
    }
    if (const char* disc_env = core::os::GetEnv("BOF3_DISC");
        disc_env != nullptr && disc_env[0] != '\0')
    {
        CheckRealDiscSkin(disc_env);
    }
}

void TestAppendedResidentState()
{
    std::array<std::uint8_t, 4> native{};
    std::array<std::uint8_t, 2> first{};
    std::array<std::uint8_t, 8> second{};
    const std::array<runtime::StateRegion, 1> base = {{{.ptr = native.data(), .size = 4U}}};
    runtime::Game game{};
    game.resident_state = base;
    const runtime::StateRegion one{.ptr = first.data(), .size = first.size()};
    bof3::AppendResidentState(game, {&one, 1U});
    const runtime::StateRegion two{.ptr = second.data(), .size = second.size()};
    bof3::AppendResidentState(game, {&two, 1U});
    CHECK(game.resident_state.size() == 3U);
    if (game.resident_state.size() == 3U)
    {
        CHECK(game.resident_state[0].ptr == native.data());
        CHECK(game.resident_state[1].ptr == first.data());
        CHECK(game.resident_state[2].ptr == second.data());
        CHECK(game.resident_state[2].size == second.size());
    }
}

} // namespace bof3::test

TEST_CASE("game_test")
{
    bof3::test::TestAppendedResidentState();
    bof3::test::TestFieldCameraSampling();
    bof3::test::TestFieldCameraCuts();
    bof3::test::TestFontCorners();
    bof3::test::TestEmiSkinBaker();
#ifdef PORT_SYMBOL_DB
    CHECK(SymbolDbTest() == 0);
#endif
}
