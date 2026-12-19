#include "console/bus/address_space.h"
#include "console/bus/arena.h"
#include "console/bus/console.h"
#include "console/gpu/precision.h"
#include "console/gpu/video.h"
#include "console/kernel/vsync.h"
#include "console/psyq/_backend.h"
#include "console/psyq/inline_c.h"
#include "console/psyq/libgpu.h"
#include "console/psyq/libgte.h"
#include "console/psyq/libspu.h"
#include "console/psyq/precision.h"
#include "console/spu/snd_snapshot.h"

#include "../test_util.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <vector>

#define CHECK(expr) ::psx::test::Check((expr), #expr, __FILE__, __LINE__)

extern "C" unsigned int PsxBackend_GteCtrlRead(unsigned reg);
extern "C" void PsxBackend_GteCtrlWrite(unsigned reg, unsigned int value);

namespace psx::test
{
namespace
{

int g_failures = 0;

void Check(bool ok, const char* expr, const char* file, int line)
{
    if (!ok)
    {
        std::fprintf(stderr, "%s:%d: FAILED: %s\n", file, line, expr);
        ++g_failures;
    }
}

std::vector<std::uint32_t> s_gp0_words;

void RecordGp0Packet(std::span<const std::uint32_t> words)
{
    s_gp0_words.insert(s_gp0_words.end(), words.begin(), words.end());
}

void TestDrawOTagChain()
{
    auto console_owner = test_util::MakeOnHeap<Console>();
    Console& console = *console_owner;
    Console* prev = SetActiveConsole(&console);

    std::array<uint64_t, 4> ot{};
    ClearOTagR(ot.data(), static_cast<int>(ot.size()));
    CHECK(isendprim(ot.data()));

    POLY_FT4 quad{};
    TILE tile{};
    SetPolyFT4(&quad);
    setRGB0(&quad, 0x11U, 0x22U, 0x33U);
    setXY4(&quad, 1, 2, 3, 4, 5, 6, 7, 8);
    SetTile(&tile);
    setRGB0(&tile, 0xAAU, 0xBBU, 0xCCU);
    setXY0(&tile, 10, 20);
    setWH(&tile, 32, 16);

    AddPrim(&ot[1], &quad);
    AddPrim(&ot[2], &tile);

    s_gp0_words.clear();
    SetGp0PacketObserver(&RecordGp0Packet);
    DrawOTag(&ot[3]);
    CHECK(s_gp0_words.size() == 12U);
    CHECK((s_gp0_words[0] >> 24U) == 0x60U);
    CHECK((s_gp0_words[3] >> 24U) == 0x2CU);

    ClearOTagR(ot.data(), static_cast<int>(ot.size()));
    CatPrim(&quad, &tile);
    AddPrims(&ot[2], &quad, &tile);
    s_gp0_words.clear();
    DrawOTag(&ot[3]);
    CHECK(s_gp0_words.size() == 12U && (s_gp0_words[0] >> 24U) == 0x2CU &&
          (s_gp0_words[9] >> 24U) == 0x60U);

    s_gp0_words.clear();
    DrawPrim(&tile);
    CHECK(s_gp0_words.size() == 3U);
    CHECK((s_gp0_words[0] >> 24U) == 0x60U);

    SetGp0PacketObserver(nullptr);
    SetActiveConsole(prev);
}

void TestPortableMacros()
{
    auto console_owner = test_util::MakeOnHeap<Console>();
    Console& console = *console_owner;
    Console* prev = SetActiveConsole(&console);

    POLY_FT4 quad{};
    TILE tile{};
    setPolyFT4(&quad);
    setRGB0(&quad, 0x11U, 0x22U, 0x33U);
    setTile(&tile);
    setRGB0(&tile, 0xAAU, 0xBBU, 0xCCU);

    std::array<uint64_t, 2> macro_ot{};
    ClearOTagR(macro_ot.data(), static_cast<int>(macro_ot.size()));
    addPrim(macro_ot.data(), &quad);
    addPrim(&macro_ot[1], &tile);
    CHECK(nextPrim(&macro_ot[1]) == &tile);
    CHECK(nextPrim(&tile) == macro_ot.data());
    CHECK(nextPrim(macro_ot.data()) == &quad);
    CHECK(isendprim(&quad));

    s_gp0_words.clear();
    SetGp0PacketObserver(&RecordGp0Packet);
    DrawOTag(&macro_ot[1]);
    CHECK(s_gp0_words.size() == 12U);
    SetGp0PacketObserver(nullptr);

    catPrim(&quad, &tile);
    termPrim(&tile);
    CHECK(nextPrim(&quad) == &tile);
    CHECK(isendprim(&tile));
    CHECK(nextPrim(&tile) == nullptr);

    SetActiveConsole(prev);
}

void ReplayOrderingTable(MemoryArenas& source, const OT_TYPE* original)
{
    const auto expected = s_gp0_words;
    std::vector<std::uint8_t> snapshot;
    CHECK(source.CaptureSnapshot(snapshot));
    source.Reset();

    MemoryArenas target;
    auto* previous = SetActiveArenas(&target);
    constexpr auto kOwner = ArenaId::GfxPrim;
    constexpr auto kIndex = static_cast<std::size_t>(kOwner);
    constexpr auto kBase = kArenaTable[kIndex].ps1_base;
    const auto queued = target.Reference(kOwner, kBase, sizeof(OT_TYPE));
    CHECK(target.RestoreSnapshot(snapshot));
    CHECK(target.Borrow(queued).Bytes().empty());

    constexpr auto kExtent = 0x200U + sizeof(TILE);
    const auto transfer = target.Borrow(target.Reference(kOwner, kBase, kExtent, alignof(OT_TYPE)));
    auto* ot = reinterpret_cast<OT_TYPE*>(transfer.Bytes().data());
    CHECK(ot != nullptr && ot != original);
    s_gp0_words.clear();
    if (ot)
    {
        DrawOTag(&ot[3]);
    }
    CHECK(s_gp0_words == expected);
    CHECK(!HasGpuTagHostFallback());
    const auto& stats = target.Diagnostics();
    CHECK(stats.high_water_bytes[kIndex] == kExtent);
    CHECK(stats.stale_references == 1U);
    std::printf("OT replay: pointer=%zu bytes, gfx high-water=%zu, stale=%llu, words=%zu\n",
                sizeof(void*), stats.high_water_bytes[kIndex],
                static_cast<unsigned long long>(stats.stale_references), s_gp0_words.size());
    SetActiveArenas(previous);
}

void TestArenaOrderingTableUsesGuestAddresses()
{
    auto console_owner = test_util::MakeOnHeap<Console>();
    Console& console = *console_owner;
    Console* prev = SetActiveConsole(&console);

    const std::span<std::uint8_t> prim_arena = console.arenas.Region(ArenaId::GfxPrim);
    auto* ot = reinterpret_cast<OT_TYPE*>(prim_arena.data());
    auto* quad = reinterpret_cast<POLY_FT4*>(prim_arena.data() + 0x100U);
    auto* tile = reinterpret_cast<TILE*>(prim_arena.data() + 0x200U);

    ClearGpuTagHostFallback();
    ClearOTagR(ot, 4);
    CHECK(isendprim(&ot[0]));
    CHECK(getaddr(&ot[1]) == 0x80020000ULL);
    CHECK(getaddr(&ot[2]) == 0x80020008ULL);
    CHECK(getaddr(&ot[3]) == 0x80020010ULL);

    SetPolyFT4(quad);
    setRGB0(quad, 0x11U, 0x22U, 0x33U);
    SetTile(tile);
    setRGB0(tile, 0xAAU, 0xBBU, 0xCCU);

    AddPrim(&ot[1], quad);
    AddPrim(&ot[2], tile);
    CHECK(getaddr(&ot[1]) == 0x80020100ULL);
    CHECK(getaddr(quad) == 0x80020000ULL);
    CHECK(getaddr(&ot[2]) == 0x80020200ULL);
    CHECK(getaddr(tile) == 0x80020008ULL);

    s_gp0_words.clear();
    SetGp0PacketObserver(&RecordGp0Packet);
    DrawOTag(&ot[3]);
    CHECK(s_gp0_words.size() == 12U);
    CHECK((s_gp0_words[0] >> 24U) == 0x60U);
    CHECK((s_gp0_words[3] >> 24U) == 0x2CU);
    ReplayOrderingTable(console.arenas, ot);
    SetGp0PacketObserver(nullptr);

    SetActiveConsole(prev);
}

std::array<PreciseVertex, 4> s_projection{};

void CaptureTriple([[maybe_unused]] const void* first, const PreciseVertex* screen)
{
    if (screen)
    {
        std::copy_n(screen, s_projection.size(), s_projection.begin());
    }
    else
    {
        s_projection = {};
    }
}

std::array<std::uint32_t, 4> ProjectQuad(std::uint32_t upper)
{
    InitGeom();
    MATRIX mat{};
    mat.m[0][0] = mat.m[1][1] = mat.m[2][2] = ONE;
    mat.t[2] = 1024;
    SetRotMatrix(&mat);
    SetTransMatrix(&mat);
    SetGeomOffset(160, 120);
    SetGeomScreen(256);
    std::array<std::uint32_t, 4> output{};
    const std::array<std::uint32_t, 2> first{0, upper | 0xfe00U};
    const std::array<std::uint32_t, 6> inputs{1,        upper,          0x10000U, upper | 0x400U,
                                              0x10001U, upper | 0xfd00U};
    gte_ldv0(first.data());
    gte_rtps();
    gte_stsxy(output.data());
    gte_ldv3c(inputs.data());
    gte_rtpt();
    gte_stsxy3(&output[1], &output[2], &output[3]);
    return output;
}

void TestPreciseProjection()
{
    SetProjectionHooks({&CaptureTriple, nullptr});
    SetPrecision(false);
    const auto reference = ProjectQuad(0);
    SetPrecision(true);
    CHECK(ProjectQuad(0xa55a0000U) == reference);
    constexpr std::array kDepths{512, 1024, 2048, 256};
    constexpr unsigned kSz0 = 16;
    for (std::size_t i = 0; i < reference.size(); ++i)
    {
        CHECK(s_projection[i].packed == reference[i]);
        CHECK(PsxBackend_GteDataRead(kSz0 + static_cast<unsigned>(i)) ==
              static_cast<unsigned>(kDepths[i]));
        const auto depth = static_cast<float>(kDepths[i]);
        CHECK(s_projection[i].depth == depth);
        CHECK(s_projection[i].x == 159.5F + static_cast<float>(i % 2) * 256.0F / depth);
        CHECK(s_projection[i].y == 119.5F + static_cast<float>(i >> 1U) * 256.0F / depth);
    }
    std::int32_t otz = 0;
    gte_avsz3();
    gte_stotz(&otz);
    CHECK(otz == (1024 + 2048 + 256) * 0x155 / ONE);
    gte_avsz4();
    gte_stotz(&otz);
    CHECK(otz == (512 + 1024 + 2048 + 256) * 0x100 / ONE);
    InvalidateProjection();
    CHECK(s_projection[0].depth == 0);
    SetPrecision(false);
    SetProjectionHooks({});
}

void TestDepthSaturation()
{
    constexpr unsigned kFlag = 31;
    constexpr unsigned kDepthSaturated = 1U << 18U;
    constexpr unsigned kDivideOverflow = 1U << 17U;
    constexpr unsigned kZsf3 = 29;
    constexpr unsigned kZsf4 = 30;
    InitGeom();
    SetGeomScreen(256);
    MATRIX mat{};
    mat.m[0][0] = mat.m[1][1] = mat.m[2][2] = ONE;
    SetRotMatrix(&mat);
    const std::array<std::uint32_t, 2> origin{};
    gte_ldv0(origin.data());
    for (const int z : {-1, 0, 128, 129, 32768, 65535, 65536})
    {
        mat.t[2] = z;
        SetTransMatrix(&mat);
        gte_rtps();
        std::int32_t sz = 0;
        std::int32_t actor_depth = 0;
        gte_stsz(&sz);
        gte_stszotz(&actor_depth);
        CHECK(sz == std::clamp(z, 0, 65535));
        CHECK(actor_depth == sz / 4);
        const auto flags = PsxBackend_GteCtrlRead(kFlag);
        CHECK(((flags & kDepthSaturated) != 0U) == (z < 0 || z > 65535));
        CHECK(((flags & kDivideOverflow) != 0U) == (z <= 128));
    }

    constexpr unsigned kSz0 = 16;
    for (unsigned i = 0; i < 4; ++i)
    {
        PsxBackend_GteDataWrite(kSz0 + i, 32768U);
    }
    std::int32_t otz = 0;
    PsxBackend_GteCtrlWrite(kZsf3, ONE);
    gte_avsz3();
    gte_stotz(&otz);
    CHECK(otz == 65535);
    CHECK((PsxBackend_GteCtrlRead(kFlag) & kDepthSaturated) != 0U);
    PsxBackend_GteCtrlWrite(kZsf4, 0xffffU);
    gte_avsz4();
    gte_stotz(&otz);
    CHECK(otz == 0);
    CHECK((PsxBackend_GteCtrlRead(kFlag) & kDepthSaturated) != 0U);
    InitGeom();
}

void TestGteLp64Abi()
{
    InitGeom();
    CHECK(ratan2(-148, 85) == -684);
    CHECK(ratan2(148, 85) == 684);
    CHECK(ratan2(-148, -85) == -1364);
    CHECK(ratan2(148, -85) == 1364);
    CHECK(SquareRoot0(144) == 12);
    CHECK(SquareRoot0(0) == 0);
    CHECK(PsxBackend_Csqrt(9 * ONE) == 3 * ONE);
    CHECK(PsxBackend_Csqrt(1) == 64);
    SetGeomScreen(512);
    CHECK(ReadGeomScreen() == 512);
    CHECK(AverageZ3(120, 240, 360) == 59);
    CHECK(AverageZ4(100, 200, 300, 400) == 62);
    MATRIX mat{};
    mat.m[0][0] = ONE;
    mat.m[1][1] = ONE;
    mat.m[2][2] = ONE;
    (void)RotMatrixY(-1024, &mat);
    CHECK(mat.m[0][0] == 0);
    CHECK(mat.m[0][2] == -4096);
    CHECK(mat.m[2][0] == 4096);
}

void TestFourByteAlignedGpuPackets()
{
    auto console_owner = test_util::MakeOnHeap<Console>();
    Console& console = *console_owner;
    Console* prev = SetActiveConsole(&console);

    const std::span<std::uint8_t> prim_arena = console.arenas.Region(ArenaId::GfxPrim);
    auto* ot = reinterpret_cast<OT_TYPE*>(prim_arena.data() + 0x04U);
    auto* quad = reinterpret_cast<POLY_FT4*>(prim_arena.data() + 0x104U);
    auto* twin = reinterpret_cast<DR_TWIN*>(prim_arena.data() + 0x204U);
    auto* mode = reinterpret_cast<DR_MODE*>(prim_arena.data() + 0x304U);

    ClearOTagR(ot, 2);
    SetPolyFT4(quad);
    RECT tw{0, 0, 0, 0};
    SetTexWindow(twin, &tw);
    SetDrawMode(mode, 0, 1, 0, &tw);
    AddPrim(&ot[0], quad);
    AddPrim(&ot[1], twin);
    AddPrim(&ot[1], mode);

    s_gp0_words.clear();
    SetGp0PacketObserver(&RecordGp0Packet);
    DrawOTag(&ot[1]);
    CHECK(s_gp0_words.size() == 13U);
    SetGp0PacketObserver(nullptr);

    SetActiveConsole(prev);
}

// NOLINTBEGIN(readability-identifier-naming)
extern "C" void _spu_FiDMA(void);

void TestSndDmaCallbackSnapshot()
{
    // SpuStart installs _spu_FiDMA on DMA channel 4 at runtime; saved states can validate first.
    Psx_SndRegisterEventCallbacks();
    EventKernel kernel;
    std::vector<std::uint8_t> snapshot;
    CHECK(kernel.CaptureVSyncSnapshot(snapshot));
    const std::uint32_t fidma_guest = PackableGuestAddress(
        reinterpret_cast<const void*>(reinterpret_cast<std::uintptr_t>(&_spu_FiDMA)));
    CHECK(fidma_guest != 0U);
    constexpr std::size_t kFidmaChannel = 4U;
    const std::size_t dma_offset =
        snapshot.size() - ((EventKernel::kDmaChCount - kFidmaChannel) * sizeof(std::uint32_t));
    std::memcpy(snapshot.data() + dma_offset, &fidma_guest, sizeof(fidma_guest));
    CHECK(EventKernel::ValidateVSyncSnapshot(snapshot));
    CHECK(kernel.RestoreVSyncSnapshot(snapshot));
}

// NOLINTEND(readability-identifier-naming)

void TestSpuVoiceAttrLp64Abi()
{
    auto console_owner = test_util::MakeOnHeap<Console>();
    Console& console = *console_owner;
    Console* prev = SetActiveConsole(&console);
    SpuInit();

    SpuVoiceAttr in{};
    in.voice = SPU_0CH;
    in.mask = SPU_VOICE_VOLL | SPU_VOICE_VOLR | SPU_VOICE_PITCH | SPU_VOICE_WDSA | SPU_VOICE_LSAX |
              SPU_VOICE_ADSR_ADSR1 | SPU_VOICE_ADSR_ADSR2;
    in.volume.left = 0x1234;
    in.volume.right = 0x2345;
    in.pitch = 0x1000U;
    in.addr = 0x1010U;
    in.loop_addr = 0x1020U;
    in.adsr1 = 0x00FFU;
    in.adsr2 = 0x1FC0U;
    SpuSetVoiceAttr(&in);

    CHECK(console.spu.ReadReg(0x00U) == 0x1234U);
    CHECK(console.spu.ReadReg(0x02U) == 0x2345U);
    CHECK(console.spu.ReadReg(0x04U) == 0x1000U);
    CHECK(console.spu.ReadReg(0x06U) == (0x1010U >> 3U));
    CHECK(console.spu.ReadReg(0x08U) == 0x00FFU);
    CHECK(console.spu.ReadReg(0x0AU) == 0x1FC0U);
    CHECK(console.spu.ReadReg(0x0EU) == (0x1020U >> 3U));

    SetActiveConsole(prev);
}

} // namespace

int RunOtAbiTest()
{
    TestDrawOTagChain();
    TestPortableMacros();
    TestArenaOrderingTableUsesGuestAddresses();
    TestGteLp64Abi();
    TestPreciseProjection();
    TestDepthSaturation();
    TestFourByteAlignedGpuPackets();
    TestSndDmaCallbackSnapshot();
    TestSpuVoiceAttrLp64Abi();
    if (g_failures != 0)
    {
        std::fprintf(stderr, "gfx_arena_test: %d failure(s)\n", g_failures);
        return 1;
    }
    return 0;
}

} // namespace psx::test

int main()
{
    return psx::test::RunOtAbiTest();
}
