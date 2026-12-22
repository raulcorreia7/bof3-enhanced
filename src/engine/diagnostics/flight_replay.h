#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace runtime
{

struct Settings;

inline constexpr std::uint32_t kFlightSchemaVersion = 1U;
inline constexpr std::size_t kDefaultFlightEventReserve = 4096U;
inline constexpr std::size_t kDefaultFlightCheckpointReserve = 512U;

enum class ReplayState : std::uint8_t
{
    Idle = 0,
    Recording = 1,
    Replaying = 2,
    Diverged = 3,
};

[[nodiscard]] constexpr std::string_view ReplayStateName(ReplayState state) noexcept
{
    switch (state)
    {
    case ReplayState::Idle:
        return "idle";
    case ReplayState::Recording:
        return "recording";
    case ReplayState::Replaying:
        return "replaying";
    case ReplayState::Diverged:
        return "diverged";
    }
    return "unknown";
}

[[nodiscard]] constexpr bool CanTransitionReplayState(ReplayState from, ReplayState to) noexcept
{
    switch (from)
    {
    case ReplayState::Idle:
        return to == ReplayState::Idle || to == ReplayState::Recording ||
               to == ReplayState::Replaying;
    case ReplayState::Recording:
        return to == ReplayState::Idle;
    case ReplayState::Replaying:
        return to == ReplayState::Idle || to == ReplayState::Diverged;
    case ReplayState::Diverged:
        return to == ReplayState::Idle;
    }
    return false;
}

enum class FlightEventKind : std::uint8_t
{
    PadInput = 0,
    SettingChange = 1,
    Command = 2,
    ModReload = 3,
    LocaleReload = 4,
    SnapshotRestore = 5,
};

[[nodiscard]] std::string_view FlightEventKindName(FlightEventKind kind) noexcept;

enum class FlightHashDomain : std::uint8_t
{
    None = 0,
    Ram = 1,
    VRAM = 2,
    Rng = 3,
};

[[nodiscard]] constexpr std::string_view FlightHashDomainName(FlightHashDomain domain) noexcept
{
    switch (domain)
    {
    case FlightHashDomain::None:
        return "none";
    case FlightHashDomain::Ram:
        return "ram";
    case FlightHashDomain::VRAM:
        return "vram";
    case FlightHashDomain::Rng:
        return "rng";
    }
    return "unknown";
}

enum class FlightMismatchKind : std::uint8_t
{
    SchemaVersion = 0,
    EngineCommit = 1,
    GameID = 2,
    GameVersion = 3,
    GameCommit = 4,
    GameABIVersion = 5,
    DecompCommit = 6,
    DiscSHA256 = 7,
    ActiveProfile = 8,
    ModCount = 9,
    ModOrder = 10,
    ModVersion = 11,
    ModDigest = 12,
    ModEnabled = 13,
    SettingValue = 14,
};

struct FlightBuildIdentity
{
    std::string engine_version;
    std::string engine_commit;
    std::string game_id;
    std::string game_version;
    std::string game_commit;
    std::uint32_t game_abi_version = 0U;
    std::string decomp_commit;

    bool operator==(const FlightBuildIdentity&) const = default;
};

struct FlightModEntry
{
    std::string id;
    std::string version;
    std::string sha256;
    bool enabled = true;
    std::string profile;

    bool operator==(const FlightModEntry&) const = default;
};

struct FlightRedactionContext
{
    std::string home_dir;
    std::string user_name;
    std::string data_dir;
    std::string exe_dir;
    std::string disc_path;
    std::string crash_root;
};

struct FlightSessionEnvelope
{
    std::uint32_t schema = kFlightSchemaVersion;
    FlightBuildIdentity build{};
    std::string disc_sha256;
    std::string disc_id;
    std::string active_profile;
    std::string replay_rules;
    std::map<std::string, std::string> initial_settings;
    std::vector<FlightModEntry> mod_stack;

    bool operator==(const FlightSessionEnvelope&) const = default;
};

struct FlightEvent
{
    std::uint64_t frame = 0U;
    FlightEventKind kind = FlightEventKind::PadInput;
    std::uint16_t pad_port1 = 0U;
    std::string key;
    std::string value;

    bool operator==(const FlightEvent&) const = default;
};

struct FlightCheckpoint
{
    std::uint64_t frame = 0U;
    std::uint64_t ram_hash = 0U;
    std::uint64_t vram_hash = 0U;
    std::uint64_t rng_hash = 0U;

    bool operator==(const FlightCheckpoint&) const = default;
};

struct FlightBundle
{
    FlightSessionEnvelope envelope{};
    std::vector<FlightEvent> events;
    std::vector<FlightCheckpoint> checkpoints;

    bool operator==(const FlightBundle&) const = default;
};

struct FlightMismatch
{
    FlightMismatchKind kind = FlightMismatchKind::SchemaVersion;
    std::string key;
    std::string expected;
    std::string actual;
    std::string message;
};

struct FlightCompatibilityReport
{
    bool compatible = true;
    std::vector<FlightMismatch> mismatches;
};

struct FlightDesyncReport
{
    bool diverged = false;
    std::uint64_t frame = 0U;
    FlightHashDomain domain = FlightHashDomain::None;
    std::uint64_t expected_hash = 0U;
    std::uint64_t actual_hash = 0U;
    std::string message;
};

struct FlightReplayCallbacks
{
    std::function<void(std::uint16_t port1)> on_pad;
    std::function<void(std::string_view key, std::string_view value)> on_setting;
    std::function<void(std::string_view command)> on_command;
    std::function<void(std::string_view detail)> on_mod_reload;
    std::function<void(std::string_view locale)> on_locale_reload;
    std::function<void(std::string_view marker)> on_snapshot_restore;
};

[[nodiscard]] FlightBuildIdentity CaptureCurrentFlightBuildIdentity();

[[nodiscard]] bool IsSensitiveSettingKey(std::string_view key) noexcept;
[[nodiscard]] bool IsPathSettingKey(std::string_view key) noexcept;
[[nodiscard]] bool IsRedactedPlaceholder(std::string_view value) noexcept;

[[nodiscard]] std::string RedactFlightText(std::string_view value,
                                           const FlightRedactionContext& ctx = {});
[[nodiscard]] std::string RedactSettingValue(std::string_view key, std::string_view value,
                                             const FlightRedactionContext& ctx = {});
[[nodiscard]] FlightSessionEnvelope RedactFlightEnvelope(const FlightSessionEnvelope& env,
                                                         const FlightRedactionContext& ctx = {});

[[nodiscard]] std::map<std::string, std::string>
CaptureSettingsSnapshot(const Settings& settings, const FlightRedactionContext& ctx = {});
void ApplySettingsSnapshot(const std::map<std::string, std::string>& snapshot, Settings& settings,
                           std::vector<std::string>* errors = nullptr);

[[nodiscard]] std::uint64_t ComputeFlightEnvelopeHash(const FlightSessionEnvelope& envelope);

[[nodiscard]] std::string SerializeFlightBundleTOML(const FlightBundle& bundle);
[[nodiscard]] bool ParseFlightBundleTOML(std::string_view text, FlightBundle& out,
                                         std::string& error_out);

[[nodiscard]] bool SaveFlightBundle(const std::filesystem::path& path, const FlightBundle& bundle,
                                    std::string* error_out = nullptr);
[[nodiscard]] bool LoadFlightBundle(const std::filesystem::path& path, FlightBundle& out,
                                    std::string* error_out = nullptr);

[[nodiscard]] FlightCompatibilityReport
ValidateFlightCompatibility(const FlightSessionEnvelope& expected,
                            const FlightSessionEnvelope& actual);

class FlightSession
{
public:
    FlightSession() = default;

    [[nodiscard]] ReplayState State() const noexcept { return m_state; }

    bool TransitionTo(ReplayState next) noexcept;

    bool StartRecording(const FlightSessionEnvelope& envelope,
                        FlightRedactionContext redaction = {});
    void RecordPadInput(std::uint64_t frame, std::uint16_t port1);
    void RecordSettingChange(std::uint64_t frame, std::string_view key, std::string_view value);
    void RecordCommand(std::uint64_t frame, std::string_view command);
    void RecordModReload(std::uint64_t frame, std::string_view detail = {});
    void RecordLocaleReload(std::uint64_t frame, std::string_view locale = {});
    void RecordSnapshotRestore(std::uint64_t frame, std::string_view marker = {});
    void RecordCheckpoint(std::uint64_t frame, std::uint64_t ram_hash, std::uint64_t vram_hash,
                          std::uint64_t rng_hash);
    bool FinishRecording() noexcept;

    bool BeginReplay(FlightBundle bundle, const FlightSessionEnvelope& current_env,
                     FlightCompatibilityReport* report_out = nullptr);
    void Reserve(std::size_t event_capacity, std::size_t checkpoint_capacity);
    [[nodiscard]] std::span<const FlightEvent> EventsForFrame(std::uint64_t frame) const noexcept;
    void ReplayFrame(std::uint64_t frame, const FlightReplayCallbacks& callbacks);
    bool VerifyCheckpoint(std::uint64_t frame, std::uint64_t ram_hash, std::uint64_t vram_hash,
                          std::uint64_t rng_hash);
    void Stop() noexcept;

    [[nodiscard]] const FlightBundle& Bundle() const noexcept { return m_bundle; }

    [[nodiscard]] const FlightDesyncReport& DesyncReport() const noexcept { return m_desync; }

private:
    ReplayState m_state = ReplayState::Idle;
    FlightRedactionContext m_redaction{};
    FlightBundle m_bundle{};
    FlightDesyncReport m_desync{};
    std::size_t m_event_cursor = 0U;
    std::size_t m_checkpoint_cursor = 0U;
};

} // namespace runtime
