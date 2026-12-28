#include "../suite.h"
#include "compat/psx/bus/address_space.h"
#include "compat/psx/bus/arena.h"
#include "engine/achievements/client.h"
#include "engine/achievements/probe.h"
#include "engine/platform/os/os.h"

#ifdef ENHANCED_RETROACHIEVEMENTS
  #include "compat/psx/cdrom/disc.h"

  #include <rc_consoles.h>
  #include <rc_hash.h>
#endif

#include "engine/core/memory/memory_view.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <doctest.h>
#include <filesystem>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace
{
using runtime::CanTransition;
using runtime::Probe;
using runtime::RestrictedFeature;
using runtime::State;
using runtime::StateName;
using runtime::ToastKind;

void CheckAreaReads()
{
    constexpr auto kArea = 1326848U;
    constexpr auto kValue = 4660U;
    const auto read = []() -> std::uint16_t { return kValue; };
    std::array<std::uint8_t, 2> data{};
    constexpr std::array<std::uint8_t, 2> kExpected{52, 18};
    CHECK((runtime::ReadArea(read, kArea, data) == 2U && data == kExpected));
    auto one = std::span(data).first(1);
    CHECK((runtime::ReadArea(read, kArea + 1U, one) == 1U && one[0] == kExpected[1]));
    CHECK(runtime::ReadArea(read, kArea + 1U, data) == 0U);
    CHECK(runtime::ReadArea(read, kArea - 1U, data) == 0U);
    CHECK(runtime::ReadArea(nullptr, kArea, data) == 0U);
    CHECK(runtime::ReadArea(read, std::numeric_limits<std::uint32_t>::max(), one) == 0U);
}

struct ArenasView final : public core::memory::IMemoryView
{
    explicit ArenasView(const psx::MemoryArenas* r) noexcept : raw(r) {}

    const psx::MemoryArenas* raw = nullptr;

    [[nodiscard]] std::size_t Read(std::uint32_t address,
                                   std::span<std::uint8_t> out) const noexcept override
    {
        for (std::size_t i = 0U; i < out.size(); ++i)
        {
            const std::uint8_t* ptr = raw->Resolve(address + static_cast<std::uint32_t>(i));
            if (ptr == nullptr)
            {
                return 0U;
            }
            out[i] = *ptr;
        }
        return out.size();
    }
};

void CheckFullRamPeek()
{
    std::vector<std::uint8_t> main_ram(psx::kRamSize, 0U);
    main_ram[0x0000U] = 0x11U;
    main_ram[0xFFFEU] = 0xAAU;
    main_ram[0xFFFFU] = 0xBBU;
    main_ram[psx::kRamSize - 4U] = 0xDEU;
    main_ram[psx::kRamSize - 3U] = 0xADU;
    main_ram[psx::kRamSize - 2U] = 0xBEU;
    main_ram[psx::kRamSize - 1U] = 0xEFU;

    auto arenas = std::make_unique<psx::MemoryArenas>();
    std::uint8_t* arena_start = arenas->Resolve(psx::kArenaRangeBase);
    CHECK(arena_start != nullptr);
    if (arena_start == nullptr)
    {
        return;
    }
    arena_start[0] = 0xCCU;
    arena_start[1] = 0xDDU;

    const ArenasView arena_view(arenas.get());

    std::array<std::uint8_t, 4> buf{};
    // Physical, KSEG0, and KSEG1 aliases all read the same top-of-RAM bytes.
    constexpr std::array<std::uint8_t, 4> kTopExpected{0xDEU, 0xADU, 0xBEU, 0xEFU};
    CHECK(runtime::ReadPsxRam(&arena_view, main_ram, psx::kRamSize - 4U, buf) == 4U);
    CHECK(buf == kTopExpected);
    CHECK(runtime::ReadPsxRam(&arena_view, main_ram, psx::kRamBase + psx::kRamSize - 4U, buf) ==
          4U);
    CHECK(buf == kTopExpected);
    CHECK(runtime::ReadPsxRam(&arena_view, main_ram, 0xA0000000U + psx::kRamSize - 4U, buf) == 4U);
    CHECK(buf == kTopExpected);

    // Cross-boundary read from main_ram (0x8000FFFE) into MemoryArenas (0x80010000).
    constexpr std::array<std::uint8_t, 4> kSeamExpected{0xAAU, 0xBBU, 0xCCU, 0xDDU};
    CHECK(runtime::ReadPsxRam(&arena_view, main_ram, 0x8000FFFEU, buf) == 4U);
    CHECK(buf == kSeamExpected);

    // Out-of-bounds, unmapped, cross-RAM-boundary, and empty reads must fail cleanly.
    CHECK(runtime::ReadPsxRam(&arena_view, main_ram, psx::kRamSize - 3U, buf) == 0U);
    CHECK(runtime::ReadPsxRam(&arena_view, main_ram, psx::kRamSize, buf) == 0U);
    CHECK(runtime::ReadPsxRam(&arena_view, main_ram, psx::kScratchpadBase, buf) == 0U);
    CHECK(runtime::ReadPsxRam(&arena_view, main_ram, 0x80200000U, buf) == 0U);
    CHECK(runtime::ReadPsxRam(&arena_view, main_ram, std::numeric_limits<std::uint32_t>::max(),
                              buf) == 0U);
    CHECK(runtime::ReadPsxRam(&arena_view, main_ram, 0U, {}) == 0U);
}

void CheckFsmTransitions()
{
    CHECK(CanTransition(State::Disabled, State::Offline));
    CHECK(CanTransition(State::Offline, State::LoggingIn));
    CHECK(CanTransition(State::LoggingIn, State::Ready));
    CHECK(CanTransition(State::Ready, State::Active));
    CHECK(CanTransition(State::Active, State::Ready));
    CHECK(CanTransition(State::Active, State::Offline));
    CHECK(CanTransition(State::Active, State::Error));
    CHECK(CanTransition(State::Error, State::Offline));
    CHECK(CanTransition(State::Error, State::LoggingIn));

    // Invalid skips must be rejected.
    CHECK(!CanTransition(State::Disabled, State::Active));
    CHECK(!CanTransition(State::Offline, State::Active));
    CHECK(!CanTransition(State::Offline, State::Ready));
    CHECK(!CanTransition(State::LoggingIn, State::Active));
    CHECK(!CanTransition(State::Error, State::Active));
    CHECK(!CanTransition(State::Error, State::Ready));

    CHECK(StateName(State::Disabled) == "Disabled");
    CHECK(StateName(State::Offline) == "Offline");
    CHECK(StateName(State::LoggingIn) == "LoggingIn");
    CHECK(StateName(State::Ready) == "Ready");
    CHECK(StateName(State::Active) == "Active");
    CHECK(StateName(State::Error) == "Error");
}

void CheckHardcoreGate()
{
    constexpr std::array kFeatures{
        RestrictedFeature::Cheats,  RestrictedFeature::Rewind, RestrictedFeature::SaveStateLoad,
        RestrictedFeature::DevRoom, RestrictedFeature::Mods,   RestrictedFeature::SpeedAssist,
    };
    for (const auto feature : kFeatures)
    {
        CHECK(!runtime::HardcoreBlocksFeature(false, feature));
        CHECK(runtime::HardcoreBlocksFeature(true, feature));
    }
    Probe probe;
    CHECK(!probe.IsHardcoreActive());
    CHECK(!probe.HardcoreBlocksFeature(RestrictedFeature::Cheats));
}

void CheckCredentialsStore()
{
    const auto tmp = std::filesystem::temp_directory_path() / "bof3_ra_cred_test.cred";
    (void)runtime::ClearCredentials(tmp);
    const std::string secret_token = "super-secret-ra-token-value";
    CHECK(!runtime::SaveCredentials(tmp, {"bad\nuser", secret_token}));
    CHECK(!runtime::SaveCredentials(tmp, {"user", "bad\ntoken"}));
    CHECK(!runtime::SaveCredentials(tmp, {std::string("bad\0user", 8), secret_token}));
    CHECK(!runtime::SaveCredentials(tmp, {"user", std::string("bad\0tok", 7)}));
    CHECK(!runtime::SaveCredentials(tmp, {"", secret_token}));
    CHECK(runtime::SaveCredentials(tmp, {"TestPlayer", secret_token}));
    const auto loaded = runtime::LoadCredentials(tmp);
    CHECK(loaded.has_value());
    if (loaded)
    {
        CHECK(loaded->username == "TestPlayer");
        CHECK(loaded->token == secret_token);
    }
#if !CORE_PLATFORM_WINDOWS
    std::error_code ec;
    const auto status = std::filesystem::status(tmp, ec);
    CHECK(!ec);
    const auto mode = status.permissions() & std::filesystem::perms::mask;
    CHECK(mode == (std::filesystem::perms::owner_read | std::filesystem::perms::owner_write));
#endif
    CHECK(runtime::ClearCredentials(tmp));
    CHECK(!runtime::LoadCredentials(tmp).has_value());
}

void CheckToasts(Probe& probe, const std::string& secret_token)
{
    probe.Login("bad\nuser", secret_token, false);
    const auto toasts = probe.TakePendingToasts();
    CHECK(!toasts.empty());
    CHECK(toasts.front().kind == ToastKind::Error);
    CHECK(!toasts.front().text.contains(secret_token));
    CHECK(probe.TakePendingToasts().empty());

    // Notifications off still suppresses non-error toasts; error still surfaces.
    probe.Configure({.enabled = true, .hardcore = false, .notifications = false, .username = "P"});
    probe.Login("", secret_token, false);
    const auto err_toasts = probe.TakePendingToasts();
    CHECK((err_toasts.size() == 1U && err_toasts.front().kind == ToastKind::Error));
}

void CheckAsyncTransportAndToasts()
{
    const auto main_thread = std::this_thread::get_id();
    const std::string secret_token = "do-not-leak-token-999";
    std::atomic<bool> worker_ran_off_thread{false};
    std::atomic<bool> callback_ran_on_sim_thread{false};
    std::atomic<int> got_status{0};
    std::string got_body;

    Probe probe;
    probe.Configure({.enabled = true, .hardcore = false, .notifications = true, .username = "P"});
    probe.SetHTTPPost(
        [&](const runtime::Request& req) -> runtime::Response
        {
            worker_ran_off_thread.store(std::this_thread::get_id() != main_thread);
            CHECK(req.post_data.contains(secret_token));
            return {.status = 200, .body = R"({"Success":true})"};
        });

    auto transport = probe.MakeAsyncTransport();
    transport({.url = "https://retroachievements.org/dorequest.php",
               .post_data = "r=login2&u=P&t=" + secret_token,
               .content_type = "application/x-www-form-urlencoded",
               .user_agent = "bof3-port/test"},
              [&](runtime::Response resp)
              {
                  callback_ran_on_sim_thread.store(std::this_thread::get_id() == main_thread);
                  got_status.store(resp.status);
                  got_body = std::move(resp.body);
              });

    CHECK(probe.PendingRequestCount() == 1U);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (probe.PendingRequestCount() > 0U && std::chrono::steady_clock::now() < deadline)
    {
        probe.Poll();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    CHECK(probe.PendingRequestCount() == 0U);
    CHECK(worker_ran_off_thread.load());
    CHECK(callback_ran_on_sim_thread.load());
    CHECK(got_status.load() == 200);
    CHECK(got_body == R"({"Success":true})");
    CHECK(!probe.StatusSummary().contains(secret_token));
    CheckToasts(probe, secret_token);
}

#ifdef ENHANCED_RETROACHIEVEMENTS
int CheckDiscHash()
{
    const auto* path = core::os::GetEnv("BOF3_DISC");
    if (!path || !*path)
    {
        return 77;
    }
    const auto disc = psx::OpenCueImage(path);
    if (!disc || !psx::VerifyDisc(*disc, "SLUS-00422", "SLUS_004.22").ok)
    {
        return 1;
    }
    rc_hash_iterator_t original{};
    rc_hash_initialize_iterator(&original, path, nullptr, 0);
    constexpr std::size_t kHashBytes = 33U;
    std::array<char, kHashBytes> expected{};
    const bool success = rc_hash_generate(expected.data(), RC_CONSOLE_PLAYSTATION, &original) != 0;
    rc_hash_destroy_iterator(&original);
    const auto actual = runtime::DiscHash(*disc);
    std::printf("CUE %s, mounted %s\n", expected.data(), actual.c_str());
    return success && !actual.empty() && actual == expected.data() ? 0 : 1;
}
#endif
} // namespace

TEST_CASE(
    "achievements_memory_test: area reads, ram peek, fsm, hardcore, credentials, and transport")
{
    CheckAreaReads();
    CheckFullRamPeek();
    CheckFsmTransitions();
    CheckHardcoreGate();
    CheckCredentialsStore();
    CheckAsyncTransportAndToasts();
}

#ifdef ENHANCED_RETROACHIEVEMENTS
namespace
{
int RunDiscHashTest(int /*argc*/, char** /*argv*/)
{
    return CheckDiscHash();
}

const test_suite::Entry kDiscEntry{"achievements_disc_test", RunDiscHashTest};
} // namespace
#endif
