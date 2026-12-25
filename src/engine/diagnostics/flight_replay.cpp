#include "engine/diagnostics/flight_replay.h"

#include "base/build_info.h"
#include "base/fs.h"
#include "base/hash.h"
#include "base/strings.h"
#include "engine/settings/setting_text.h"
#include "engine/settings/settings_table.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace runtime
{
namespace
{

constexpr int kFlightHexBase = 16;
constexpr std::uint8_t kFieldSep = 0x1FU;
constexpr std::string_view kRedactedTag = "<REDACTED>";
constexpr std::string_view kPathTag = "<PATH>";

constexpr std::array<std::string_view, 15> kSensitiveKeyTokens = {
    "token",       "secret", "password", "passwd", "credential", "api_key",   "apikey",      "auth",
    "private_key", "bearer", "cookie",   "email",  "username",   "user_name", "session_key",
};

constexpr std::array<std::string_view, 10> kSecretValuePrefixes = {
    "ghp_", "gho_", "ghu_", "ghs_", "ghr_", "sk-", "aiza", "akia", "xoxb-", "xoxp-",
};

constexpr std::array<std::string_view, 8> kRedactedPlaceholders = {
    "<REDACTED>", "<PATH>", "<HOME>", "<USER>", "<DATA>", "<APP>", "<DISC>", "<CRASHES>",
};

void FlightReplaceAll(std::string& text, std::string_view needle, std::string_view repl)
{
    if (needle.empty() || needle == repl)
    {
        return;
    }
    std::size_t pos = 0U;
    while ((pos = text.find(needle, pos)) != std::string::npos)
    {
        text.replace(pos, needle.size(), repl);
        pos += repl.size();
    }
}

bool IsFlightPathTokenChar(char c) noexcept
{
    return c != ' ' && c != '\t' && c != '\r' && c != '\n' && c != '"' && c != '\'' && c != ')' &&
           c != ']' && c != ',' && c != ';';
}

bool IsFlightAbsolutePathStart(std::string_view text, std::size_t idx) noexcept
{
    if (text[idx] == '/')
    {
        return idx == 0U || text[idx - 1U] == ' ' || text[idx - 1U] == '"' ||
               text[idx - 1U] == '\'' || text[idx - 1U] == '\n' || text[idx - 1U] == '=';
    }
    const bool unc = text[idx] == '\\' && idx + 1U < text.size() && text[idx + 1U] == '\\';
    if (unc)
    {
        return idx == 0U || text[idx - 1U] == ' ' || text[idx - 1U] == '"' || text[idx - 1U] == '=';
    }
    const bool drive =
        (text[idx] >= 'A' && text[idx] <= 'Z') || (text[idx] >= 'a' && text[idx] <= 'z');
    return drive && idx + 2U < text.size() && text[idx + 1U] == ':' &&
           (text[idx + 2U] == '\\' || text[idx + 2U] == '/');
}

void RedactAbsolutePaths(std::string& text)
{
    std::size_t i = 0U;
    while (i + 1U < text.size())
    {
        if (!IsFlightAbsolutePathStart(text, i))
        {
            ++i;
            continue;
        }
        std::size_t end = i;
        while (end < text.size() && IsFlightPathTokenChar(text[end]))
        {
            ++end;
        }
        const std::string_view tok(text.data() + i, end - i);
        const bool has_sep =
            tok.find('/') != std::string_view::npos || tok.find('\\') != std::string_view::npos;
        if (tok.size() > 1U && has_sep && tok.find('<') == std::string_view::npos)
        {
            text.replace(i, end - i, kPathTag);
            i += kPathTag.size();
            continue;
        }
        i = end;
    }
}

bool ContainsSecretTokenPrefix(std::string_view lower_text) noexcept
{
    return std::ranges::any_of(kSecretValuePrefixes, [&](std::string_view prefix)
                               { return lower_text.find(prefix) != std::string_view::npos; });
}

std::string_view StripOptionPrefix(std::string_view key) noexcept
{
    while (key.starts_with('-'))
    {
        key.remove_prefix(1U);
    }
    return key;
}

void RedactInlineAssignments(std::string& text)
{
    std::size_t pos = 0U;
    while (pos < text.size())
    {
        const std::size_t eq = text.find_first_of("=:", pos);
        if (eq == std::string::npos)
        {
            break;
        }
        std::size_t key_start = eq;
        while (key_start > 0U && text[key_start - 1U] != ' ' && text[key_start - 1U] != '\t' &&
               text[key_start - 1U] != ',' && text[key_start - 1U] != ';')
        {
            --key_start;
        }
        std::size_t val_end = eq + 1U;
        while (val_end < text.size() && text[val_end] != ' ' && text[val_end] != '\t' &&
               text[val_end] != '\n' && text[val_end] != ',' && text[val_end] != ';')
        {
            ++val_end;
        }
        const std::string_view key =
            StripOptionPrefix(std::string_view(text.data() + key_start, eq - key_start));
        if (IsSensitiveSettingKey(key) && val_end > eq + 1U)
        {
            text.replace(eq + 1U, val_end - (eq + 1U), kRedactedTag);
            pos = eq + 1U + kRedactedTag.size();
            continue;
        }
        pos = eq + 1U;
    }
}

bool HasExactSegment(std::string_view lower_key, std::string_view segment) noexcept
{
    return lower_key == segment || lower_key.ends_with("." + std::string(segment)) ||
           lower_key.ends_with("_" + std::string(segment));
}

void HashText(std::uint64_t& hash, std::string_view text) noexcept
{
    const auto* ptr = reinterpret_cast<const std::uint8_t*>(text.data());
    hash = core::Fnv1a64Update(hash, std::span<const std::uint8_t>(ptr, text.size()));
    hash = core::Fnv1a64Update(hash, std::span<const std::uint8_t>(&kFieldSep, 1U));
}

void HashUint64(std::uint64_t& hash, std::uint64_t value) noexcept
{
    const std::string text = std::format("{}", value);
    HashText(hash, text);
}

std::string FormatHashHex(std::uint64_t value)
{
    return std::format("{:016x}", value);
}

bool ParseHashHex(std::string_view text, std::uint64_t& out) noexcept
{
    if (text.starts_with("0x") || text.starts_with("0X"))
    {
        text.remove_prefix(2U);
    }
    if (text.empty())
    {
        return false;
    }
    const auto [end, ec] =
        std::from_chars(text.data(), text.data() + text.size(), out, kFlightHexBase);
    return ec == std::errc{} && end == text.data() + text.size();
}

std::optional<FlightEventKind> ParseFlightEventKind(std::string_view name) noexcept
{
    if (name == "pad")
    {
        return FlightEventKind::PadInput;
    }
    if (name == "setting")
    {
        return FlightEventKind::SettingChange;
    }
    if (name == "command")
    {
        return FlightEventKind::Command;
    }
    if (name == "mod_reload")
    {
        return FlightEventKind::ModReload;
    }
    if (name == "locale_reload")
    {
        return FlightEventKind::LocaleReload;
    }
    if (name == "snapshot_restore")
    {
        return FlightEventKind::SnapshotRestore;
    }
    return std::nullopt;
}

std::string ReadStringField(const toml::table& tbl, std::string_view key)
{
    if (const auto val = tbl[key].value<std::string>())
    {
        return *val;
    }
    return {};
}

std::uint64_t ReadUintField(const toml::table& tbl, std::string_view key, bool& ok) noexcept
{
    const auto val = tbl[key].value<std::int64_t>();
    if (!val || *val < 0)
    {
        ok = false;
        return 0U;
    }
    return static_cast<std::uint64_t>(*val);
}

toml::table BuildTOMLBuildTable(const FlightBuildIdentity& build)
{
    toml::table tbl;
    tbl.insert_or_assign("engine_version", build.engine_version);
    tbl.insert_or_assign("engine_commit", build.engine_commit);
    tbl.insert_or_assign("game_id", build.game_id);
    tbl.insert_or_assign("game_version", build.game_version);
    tbl.insert_or_assign("game_commit", build.game_commit);
    tbl.insert_or_assign("game_abi_version", static_cast<std::int64_t>(build.game_abi_version));
    tbl.insert_or_assign("decomp_commit", build.decomp_commit);
    return tbl;
}

toml::array BuildTOMLModsArray(const std::vector<FlightModEntry>& mods)
{
    toml::array arr;
    for (const FlightModEntry& mod : mods)
    {
        toml::table entry;
        entry.insert_or_assign("id", mod.id);
        entry.insert_or_assign("version", mod.version);
        entry.insert_or_assign("sha256", mod.sha256);
        entry.insert_or_assign("enabled", mod.enabled);
        entry.insert_or_assign("profile", mod.profile);
        arr.push_back(std::move(entry));
    }
    return arr;
}

toml::array BuildTOMLEventsArray(const std::vector<FlightEvent>& events)
{
    toml::array arr;
    for (const FlightEvent& ev : events)
    {
        toml::table entry;
        entry.insert_or_assign("frame", static_cast<std::int64_t>(ev.frame));
        entry.insert_or_assign("kind", std::string(FlightEventKindName(ev.kind)));
        if (ev.kind == FlightEventKind::PadInput)
        {
            entry.insert_or_assign("pad_port1", static_cast<std::int64_t>(ev.pad_port1));
        }
        if (!ev.key.empty())
        {
            entry.insert_or_assign("key", ev.key);
        }
        if (!ev.value.empty())
        {
            entry.insert_or_assign("value", ev.value);
        }
        arr.push_back(std::move(entry));
    }
    return arr;
}

toml::array BuildTOMLCheckpointsArray(const std::vector<FlightCheckpoint>& checkpoints)
{
    toml::array arr;
    for (const FlightCheckpoint& cp : checkpoints)
    {
        toml::table entry;
        entry.insert_or_assign("frame", static_cast<std::int64_t>(cp.frame));
        entry.insert_or_assign("ram_hash", FormatHashHex(cp.ram_hash));
        entry.insert_or_assign("vram_hash", FormatHashHex(cp.vram_hash));
        entry.insert_or_assign("rng_hash", FormatHashHex(cp.rng_hash));
        arr.push_back(std::move(entry));
    }
    return arr;
}

bool ParseBuildSection(const toml::table& root, FlightBuildIdentity& out, std::string& error_out)
{
    const toml::table* tbl = root["build"].as_table();
    if (tbl == nullptr)
    {
        return true;
    }
    out.engine_version = ReadStringField(*tbl, "engine_version");
    out.engine_commit = ReadStringField(*tbl, "engine_commit");
    out.game_id = ReadStringField(*tbl, "game_id");
    out.game_version = ReadStringField(*tbl, "game_version");
    out.game_commit = ReadStringField(*tbl, "game_commit");
    out.decomp_commit = ReadStringField(*tbl, "decomp_commit");
    if (tbl->contains("game_abi_version"))
    {
        bool ok = true;
        const std::uint64_t abi = ReadUintField(*tbl, "game_abi_version", ok);
        if (!ok || abi > std::numeric_limits<std::uint32_t>::max())
        {
            error_out = "invalid build.game_abi_version";
            return false;
        }
        out.game_abi_version = static_cast<std::uint32_t>(abi);
    }
    return true;
}

bool ParseModsSection(const toml::table& root, std::vector<FlightModEntry>& out,
                      std::string& error_out)
{
    const toml::array* arr = root["mods"].as_array();
    if (arr == nullptr)
    {
        return true;
    }
    for (const toml::node& node : *arr)
    {
        const toml::table* tbl = node.as_table();
        if (tbl == nullptr)
        {
            error_out = "mods entry must be a table";
            return false;
        }
        FlightModEntry entry{};
        entry.id = ReadStringField(*tbl, "id");
        entry.version = ReadStringField(*tbl, "version");
        entry.sha256 = ReadStringField(*tbl, "sha256");
        entry.enabled = (*tbl)["enabled"].value_or(true);
        entry.profile = ReadStringField(*tbl, "profile");
        out.push_back(std::move(entry));
    }
    return true;
}

bool ParseSingleEvent(const toml::table& tbl, FlightEvent& out, std::string& error_out)
{
    bool ok = true;
    const std::uint64_t frame = ReadUintField(tbl, "frame", ok);
    const auto kind = ParseFlightEventKind(ReadStringField(tbl, "kind"));
    if (!ok || !kind)
    {
        error_out = "invalid event frame or kind";
        return false;
    }
    out = FlightEvent{.frame = frame, .kind = *kind, .pad_port1 = 0U, .key = {}, .value = {}};
    if (*kind == FlightEventKind::PadInput)
    {
        const std::uint64_t pad = ReadUintField(tbl, "pad_port1", ok);
        if (!ok || pad > std::numeric_limits<std::uint16_t>::max())
        {
            error_out = "invalid event pad_port1";
            return false;
        }
        out.pad_port1 = static_cast<std::uint16_t>(pad);
    }
    out.key = ReadStringField(tbl, "key");
    out.value = ReadStringField(tbl, "value");
    return true;
}

bool ParseEventsSection(const toml::table& root, std::vector<FlightEvent>& out,
                        std::string& error_out)
{
    const toml::array* arr = root["events"].as_array();
    if (arr == nullptr)
    {
        return true;
    }
    for (const toml::node& node : *arr)
    {
        const toml::table* tbl = node.as_table();
        if (tbl == nullptr)
        {
            error_out = "events entry must be a table";
            return false;
        }
        FlightEvent ev{};
        if (!ParseSingleEvent(*tbl, ev, error_out))
        {
            return false;
        }
        out.push_back(std::move(ev));
    }
    return true;
}

bool ParseCheckpointsSection(const toml::table& root, std::vector<FlightCheckpoint>& out,
                             std::string& error_out)
{
    const toml::array* arr = root["checkpoints"].as_array();
    if (arr == nullptr)
    {
        return true;
    }
    for (const toml::node& node : *arr)
    {
        const toml::table* tbl = node.as_table();
        if (tbl == nullptr)
        {
            error_out = "checkpoints entry must be a table";
            return false;
        }
        bool ok = true;
        FlightCheckpoint cp{
            .frame = ReadUintField(*tbl, "frame", ok),
            .ram_hash = 0U,
            .vram_hash = 0U,
            .rng_hash = 0U,
        };
        if (!ok || !ParseHashHex(ReadStringField(*tbl, "ram_hash"), cp.ram_hash) ||
            !ParseHashHex(ReadStringField(*tbl, "vram_hash"), cp.vram_hash) ||
            !ParseHashHex(ReadStringField(*tbl, "rng_hash"), cp.rng_hash))
        {
            error_out = "invalid checkpoint frame or hash";
            return false;
        }
        out.push_back(cp);
    }
    return true;
}

void AddMismatch(FlightCompatibilityReport& report, FlightMismatchKind kind, std::string key,
                 std::string expected, std::string actual, std::string message)
{
    report.compatible = false;
    report.mismatches.push_back(FlightMismatch{
        .kind = kind,
        .key = std::move(key),
        .expected = std::move(expected),
        .actual = std::move(actual),
        .message = std::move(message),
    });
}

void CompareOptionalField(FlightCompatibilityReport& report, FlightMismatchKind kind,
                          std::string_view key, std::string_view expected, std::string_view actual)
{
    if (!expected.empty() && !IsRedactedPlaceholder(expected) && expected != actual)
    {
        AddMismatch(report, kind, std::string(key), std::string(expected), std::string(actual),
                    std::format(R"({} mismatch: expected "{}", got "{}")", key, expected, actual));
    }
}

void CompareBuildIdentity(FlightCompatibilityReport& report, const FlightBuildIdentity& expected,
                          const FlightBuildIdentity& actual)
{
    CompareOptionalField(report, FlightMismatchKind::EngineCommit, "build.engine_commit",
                         expected.engine_commit, actual.engine_commit);
    CompareOptionalField(report, FlightMismatchKind::GameID, "build.game_id", expected.game_id,
                         actual.game_id);
    CompareOptionalField(report, FlightMismatchKind::GameVersion, "build.game_version",
                         expected.game_version, actual.game_version);
    CompareOptionalField(report, FlightMismatchKind::GameCommit, "build.game_commit",
                         expected.game_commit, actual.game_commit);
    if (expected.game_abi_version != 0U && expected.game_abi_version != actual.game_abi_version)
    {
        AddMismatch(report, FlightMismatchKind::GameABIVersion, "build.game_abi_version",
                    std::to_string(expected.game_abi_version),
                    std::to_string(actual.game_abi_version),
                    std::format("game ABI mismatch: expected {}, got {}", expected.game_abi_version,
                                actual.game_abi_version));
    }
    CompareOptionalField(report, FlightMismatchKind::DecompCommit, "build.decomp_commit",
                         expected.decomp_commit, actual.decomp_commit);
}

void CompareModEntry(FlightCompatibilityReport& report, std::size_t index,
                     const FlightModEntry& expected, const FlightModEntry& actual)
{
    const std::string slot = std::format("mods[{}]", index);
    if (expected.id != actual.id)
    {
        AddMismatch(report, FlightMismatchKind::ModOrder, slot, expected.id, actual.id,
                    std::format(R"(mod order mismatch at index {}: expected "{}", got "{}")", index,
                                expected.id, actual.id));
        return;
    }
    if (!expected.version.empty() && expected.version != actual.version)
    {
        AddMismatch(report, FlightMismatchKind::ModVersion, expected.id, expected.version,
                    actual.version,
                    std::format(R"(mod "{}" version mismatch: expected "{}", got "{}")",
                                expected.id, expected.version, actual.version));
    }
    if (!expected.sha256.empty() && expected.sha256 != actual.sha256)
    {
        AddMismatch(report, FlightMismatchKind::ModDigest, expected.id, expected.sha256,
                    actual.sha256,
                    std::format(R"(mod "{}" digest mismatch: expected "{}", got "{}")", expected.id,
                                expected.sha256, actual.sha256));
    }
    if (expected.enabled != actual.enabled)
    {
        AddMismatch(report, FlightMismatchKind::ModEnabled, expected.id,
                    expected.enabled ? "true" : "false", actual.enabled ? "true" : "false",
                    std::format(R"(mod "{}" enabled state mismatch)", expected.id));
    }
}

void CompareSettings(FlightCompatibilityReport& report,
                     const std::map<std::string, std::string>& expected,
                     const std::map<std::string, std::string>& actual)
{
    for (const auto& [key, exp_val] : expected)
    {
        if (IsRedactedPlaceholder(exp_val))
        {
            continue;
        }
        const auto it = actual.find(key);
        const std::string_view act_val = it == actual.end() ? std::string_view{} : it->second;
        if (it == actual.end() || exp_val != act_val)
        {
            AddMismatch(report, FlightMismatchKind::SettingValue, key, exp_val,
                        std::string(act_val),
                        std::format(R"(setting "{}" mismatch: expected "{}", got "{}")", key,
                                    exp_val, act_val));
        }
    }
}

template <typename Fn, typename... Args> void InvokeIf(const Fn& fn, Args&&... args)
{
    if (fn)
    {
        fn(std::forward<Args>(args)...);
    }
}

void DispatchFlightEvent(const FlightEvent& ev, const FlightReplayCallbacks& callbacks)
{
    switch (ev.kind)
    {
    case FlightEventKind::PadInput:
        InvokeIf(callbacks.on_pad, ev.pad_port1);
        break;
    case FlightEventKind::SettingChange:
        InvokeIf(callbacks.on_setting, ev.key, ev.value);
        break;
    case FlightEventKind::Command:
        InvokeIf(callbacks.on_command, ev.value);
        break;
    case FlightEventKind::ModReload:
        InvokeIf(callbacks.on_mod_reload, ev.value);
        break;
    case FlightEventKind::LocaleReload:
        InvokeIf(callbacks.on_locale_reload, ev.value);
        break;
    case FlightEventKind::SnapshotRestore:
        InvokeIf(callbacks.on_snapshot_restore, ev.value);
        break;
    }
}

FlightDesyncReport MakeDesync(std::uint64_t frame, FlightHashDomain domain, std::uint64_t expected,
                              std::uint64_t actual)
{
    return FlightDesyncReport{
        .diverged = true,
        .frame = frame,
        .domain = domain,
        .expected_hash = expected,
        .actual_hash = actual,
        .message = std::format("desync at frame {} in domain {}: expected {:016x}, got {:016x}",
                               frame, FlightHashDomainName(domain), expected, actual),
    };
}

bool ParseEnvelopeMetadata(const toml::table& root, FlightSessionEnvelope& out,
                           std::string& error_out)
{
    if (!ParseBuildSection(root, out.build, error_out))
    {
        return false;
    }
    if (const toml::table* disc = root["disc"].as_table(); disc != nullptr)
    {
        out.disc_sha256 = ReadStringField(*disc, "sha256");
        out.disc_id = ReadStringField(*disc, "id");
        out.active_profile = ReadStringField(*disc, "active_profile");
        out.replay_rules = ReadStringField(*disc, "replay_rules");
    }
    if (const toml::table* settings = root["settings"].as_table(); settings != nullptr)
    {
        for (const auto& [k, v] : *settings)
        {
            if (const auto s = v.value<std::string>())
            {
                out.initial_settings.emplace(std::string(k.str()), *s);
            }
        }
    }
    return true;
}

bool VerifyIntegritySection(const toml::table& root, const FlightSessionEnvelope& envelope,
                            std::string& error_out)
{
    const toml::table* integrity = root["integrity"].as_table();
    if (integrity == nullptr)
    {
        return true;
    }
    std::uint64_t expected_hash = 0U;
    if (!ParseHashHex(ReadStringField(*integrity, "envelope_fnv1a64"), expected_hash) ||
        expected_hash != ComputeFlightEnvelopeHash(envelope))
    {
        error_out = "flight envelope integrity hash mismatch";
        return false;
    }
    return true;
}

} // namespace

std::string_view FlightEventKindName(FlightEventKind kind) noexcept
{
    switch (kind)
    {
    case FlightEventKind::PadInput:
        return "pad";
    case FlightEventKind::SettingChange:
        return "setting";
    case FlightEventKind::Command:
        return "command";
    case FlightEventKind::ModReload:
        return "mod_reload";
    case FlightEventKind::LocaleReload:
        return "locale_reload";
    case FlightEventKind::SnapshotRestore:
        return "snapshot_restore";
    }
    return "unknown";
}

FlightBuildIdentity CaptureCurrentFlightBuildIdentity()
{
    const core::BuildInfo& build = core::GetBuildInfo();
    const core::RuntimeModuleInfo game = core::GetActiveGameModuleInfo();
    std::string decomp_commit = game.decomp_git_commit;
    if (decomp_commit.empty() && build.decomp_git_commit != nullptr)
    {
        decomp_commit = build.decomp_git_commit;
    }
    return FlightBuildIdentity{
        .engine_version = build.version != nullptr ? build.version : "",
        .engine_commit = build.git_commit != nullptr ? build.git_commit : "",
        .game_id = game.id,
        .game_version = game.version,
        .game_commit = game.git_commit,
        .game_abi_version = game.abi_version,
        .decomp_commit = std::move(decomp_commit),
    };
}

bool IsSensitiveSettingKey(std::string_view key) noexcept
{
    if (key.empty())
    {
        return false;
    }
    const std::string lower = core::LowerAscii(key);
    for (const std::string_view token : kSensitiveKeyTokens)
    {
        if (lower.find(token) != std::string::npos)
        {
            return true;
        }
    }
    return HasExactSegment(lower, "user") || lower.find(".user.") != std::string::npos;
}

bool IsPathSettingKey(std::string_view key) noexcept
{
    if (key.empty())
    {
        return false;
    }
    const std::string lower = core::LowerAscii(key);
    return HasExactSegment(lower, "path") || HasExactSegment(lower, "dir") ||
           HasExactSegment(lower, "file") || lower == "disc" || lower == "executable" ||
           lower == "save_mcr" || lower == "save_io" || lower == "home_dir";
}

bool IsRedactedPlaceholder(std::string_view value) noexcept
{
    return std::ranges::any_of(
        kRedactedPlaceholders, [&](std::string_view placeholder)
        { return value == placeholder || value.find(placeholder) != std::string_view::npos; });
}

std::string RedactFlightText(std::string_view value, const FlightRedactionContext& ctx)
{
    std::string out(value);
    const std::array<std::pair<std::string_view, std::string_view>, 6> replacements = {{
        {ctx.crash_root, "<CRASHES>"},
        {ctx.disc_path, "<DISC>"},
        {ctx.data_dir, "<DATA>"},
        {ctx.exe_dir, "<APP>"},
        {ctx.home_dir, "<HOME>"},
        {ctx.user_name, "<USER>"},
    }};
    for (const auto& [needle, repl] : replacements)
    {
        FlightReplaceAll(out, needle, repl);
    }
    const std::string lower = core::LowerAscii(out);
    if (core::StartsWithIgnoreCaseAscii(out, "bearer ") || ContainsSecretTokenPrefix(lower))
    {
        return std::string(kRedactedTag);
    }
    RedactInlineAssignments(out);
    RedactAbsolutePaths(out);
    return out;
}

std::string RedactSettingValue(std::string_view key, std::string_view value,
                               const FlightRedactionContext& ctx)
{
    if (value.empty())
    {
        return {};
    }
    if (IsSensitiveSettingKey(key))
    {
        return std::string(kRedactedTag);
    }
    if (IsPathSettingKey(key))
    {
        return std::string(kPathTag);
    }
    return RedactFlightText(value, ctx);
}

FlightSessionEnvelope RedactFlightEnvelope(const FlightSessionEnvelope& env,
                                           const FlightRedactionContext& ctx)
{
    FlightSessionEnvelope out = env;
    out.disc_id = RedactFlightText(out.disc_id, ctx);
    out.active_profile = RedactFlightText(out.active_profile, ctx);
    out.replay_rules = RedactFlightText(out.replay_rules, ctx);
    out.initial_settings.clear();
    for (const auto& [key, val] : env.initial_settings)
    {
        out.initial_settings.emplace(key, RedactSettingValue(key, val, ctx));
    }
    for (FlightModEntry& mod : out.mod_stack)
    {
        mod.profile = RedactFlightText(mod.profile, ctx);
    }
    return out;
}

std::map<std::string, std::string> CaptureSettingsSnapshot(const Settings& settings,
                                                           const FlightRedactionContext& ctx)
{
    std::map<std::string, std::string> out;
    for (const SettingSpec& spec : SettingsTable())
    {
        const std::string raw = FormatSettingValue(settings, spec.id);
        if (spec.type == SettingType::Path)
        {
            out.emplace(std::string(spec.id), raw.empty() ? std::string{} : std::string(kPathTag));
            continue;
        }
        out.emplace(std::string(spec.id), RedactSettingValue(spec.id, raw, ctx));
    }
    return out;
}

void ApplySettingsSnapshot(const std::map<std::string, std::string>& snapshot, Settings& settings,
                           std::vector<std::string>* errors)
{
    for (const auto& [key, value] : snapshot)
    {
        if (IsRedactedPlaceholder(value))
        {
            continue;
        }
        std::string err;
        if (!ApplySettingText(settings, key, value, err) && errors != nullptr)
        {
            errors->push_back(std::move(err));
        }
    }
}

std::uint64_t ComputeFlightEnvelopeHash(const FlightSessionEnvelope& envelope)
{
    std::uint64_t hash = core::kFnv1a64OffsetBasis;
    HashUint64(hash, envelope.schema);
    HashText(hash, envelope.build.engine_version);
    HashText(hash, envelope.build.engine_commit);
    HashText(hash, envelope.build.game_id);
    HashText(hash, envelope.build.game_version);
    HashText(hash, envelope.build.game_commit);
    HashUint64(hash, envelope.build.game_abi_version);
    HashText(hash, envelope.build.decomp_commit);
    HashText(hash, envelope.disc_sha256);
    HashText(hash, envelope.disc_id);
    HashText(hash, envelope.active_profile);
    HashText(hash, envelope.replay_rules);
    for (const auto& [key, value] : envelope.initial_settings)
    {
        HashText(hash, key);
        HashText(hash, value);
    }
    for (const FlightModEntry& mod : envelope.mod_stack)
    {
        HashText(hash, mod.id);
        HashText(hash, mod.version);
        HashText(hash, mod.sha256);
        HashText(hash, mod.enabled ? "1" : "0");
        HashText(hash, mod.profile);
    }
    return hash;
}

std::string SerializeFlightBundleTOML(const FlightBundle& bundle)
{
    toml::table root;
    root.insert_or_assign("schema", static_cast<std::int64_t>(bundle.envelope.schema));
    root.insert_or_assign("build", BuildTOMLBuildTable(bundle.envelope.build));

    toml::table disc;
    disc.insert_or_assign("sha256", bundle.envelope.disc_sha256);
    disc.insert_or_assign("id", bundle.envelope.disc_id);
    disc.insert_or_assign("active_profile", bundle.envelope.active_profile);
    disc.insert_or_assign("replay_rules", bundle.envelope.replay_rules);
    root.insert_or_assign("disc", std::move(disc));

    toml::table settings;
    for (const auto& [key, value] : bundle.envelope.initial_settings)
    {
        settings.insert_or_assign(key, value);
    }
    root.insert_or_assign("settings", std::move(settings));
    root.insert_or_assign("mods", BuildTOMLModsArray(bundle.envelope.mod_stack));
    root.insert_or_assign("events", BuildTOMLEventsArray(bundle.events));
    root.insert_or_assign("checkpoints", BuildTOMLCheckpointsArray(bundle.checkpoints));

    toml::table integrity;
    integrity.insert_or_assign("envelope_fnv1a64",
                               FormatHashHex(ComputeFlightEnvelopeHash(bundle.envelope)));
    root.insert_or_assign("integrity", std::move(integrity));

    std::ostringstream out;
    out << root << '\n';
    return out.str();
}

bool ParseFlightBundleTOML(std::string_view text, FlightBundle& out, std::string& error_out)
{
    out = {};
    error_out.clear();
    const toml::parse_result parsed = toml::parse(text);
    if (!parsed)
    {
        error_out = std::string(parsed.error().description());
        return false;
    }
    const toml::table& root = parsed.table();
    const auto schema = root["schema"].value<std::int64_t>();
    if (!schema || std::cmp_not_equal(*schema, kFlightSchemaVersion))
    {
        error_out = "unsupported or missing flight schema version";
        return false;
    }
    out.envelope.schema = static_cast<std::uint32_t>(*schema);
    if (!ParseEnvelopeMetadata(root, out.envelope, error_out) ||
        !ParseModsSection(root, out.envelope.mod_stack, error_out) ||
        !ParseEventsSection(root, out.events, error_out) ||
        !ParseCheckpointsSection(root, out.checkpoints, error_out))
    {
        return false;
    }
    return VerifyIntegritySection(root, out.envelope, error_out);
}

bool SaveFlightBundle(const std::filesystem::path& path, const FlightBundle& bundle,
                      std::string* error_out)
{
    const std::string text = SerializeFlightBundleTOML(bundle);
    const std::span<const std::uint8_t> bytes(reinterpret_cast<const std::uint8_t*>(text.data()),
                                              text.size());
    return core::WriteFileAtomic(path, bytes, error_out);
}

bool LoadFlightBundle(const std::filesystem::path& path, FlightBundle& out, std::string* error_out)
{
    const auto bytes = core::ReadFileBytes(path, error_out);
    if (!bytes)
    {
        return false;
    }
    std::string err;
    const std::string_view text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    if (!ParseFlightBundleTOML(text, out, err))
    {
        if (error_out != nullptr)
        {
            *error_out = std::move(err);
        }
        return false;
    }
    return true;
}

FlightCompatibilityReport ValidateFlightCompatibility(const FlightSessionEnvelope& expected,
                                                      const FlightSessionEnvelope& actual)
{
    FlightCompatibilityReport report{};
    if (expected.schema != actual.schema)
    {
        AddMismatch(
            report, FlightMismatchKind::SchemaVersion, "schema", std::to_string(expected.schema),
            std::to_string(actual.schema),
            std::format("schema mismatch: expected {}, got {}", expected.schema, actual.schema));
    }
    CompareBuildIdentity(report, expected.build, actual.build);
    CompareOptionalField(report, FlightMismatchKind::DiscSHA256, "disc.sha256",
                         expected.disc_sha256, actual.disc_sha256);
    CompareOptionalField(report, FlightMismatchKind::ActiveProfile, "disc.active_profile",
                         expected.active_profile, actual.active_profile);
    if (expected.mod_stack.size() != actual.mod_stack.size())
    {
        AddMismatch(report, FlightMismatchKind::ModCount, "mods",
                    std::to_string(expected.mod_stack.size()),
                    std::to_string(actual.mod_stack.size()),
                    std::format("mod stack count mismatch: expected {}, got {}",
                                expected.mod_stack.size(), actual.mod_stack.size()));
    }
    const std::size_t shared = std::min(expected.mod_stack.size(), actual.mod_stack.size());
    for (std::size_t i = 0U; i < shared; ++i)
    {
        CompareModEntry(report, i, expected.mod_stack[i], actual.mod_stack[i]);
    }
    CompareSettings(report, expected.initial_settings, actual.initial_settings);
    return report;
}

bool FlightSession::TransitionTo(ReplayState next) noexcept
{
    if (!CanTransitionReplayState(m_state, next))
    {
        return false;
    }
    m_state = next;
    return true;
}

bool FlightSession::StartRecording(const FlightSessionEnvelope& envelope,
                                   FlightRedactionContext redaction)
{
    if (!TransitionTo(ReplayState::Recording))
    {
        return false;
    }
    m_redaction = std::move(redaction);
    m_bundle = FlightBundle{
        .envelope = RedactFlightEnvelope(envelope, m_redaction),
        .events = {},
        .checkpoints = {},
    };
    m_bundle.events.reserve(kDefaultFlightEventReserve);
    m_bundle.checkpoints.reserve(kDefaultFlightCheckpointReserve);
    m_desync = {};
    m_event_cursor = 0U;
    m_checkpoint_cursor = 0U;
    return true;
}

void FlightSession::RecordPadInput(std::uint64_t frame, std::uint16_t port1)
{
    if (m_state != ReplayState::Recording)
    {
        return;
    }
    m_bundle.events.push_back(FlightEvent{
        .frame = frame,
        .kind = FlightEventKind::PadInput,
        .pad_port1 = port1,
        .key = {},
        .value = {},
    });
}

void FlightSession::RecordSettingChange(std::uint64_t frame, std::string_view key,
                                        std::string_view value)
{
    if (m_state != ReplayState::Recording)
    {
        return;
    }
    m_bundle.events.push_back(FlightEvent{
        .frame = frame,
        .kind = FlightEventKind::SettingChange,
        .pad_port1 = 0U,
        .key = std::string(key),
        .value = RedactSettingValue(key, value, m_redaction),
    });
}

void FlightSession::RecordCommand(std::uint64_t frame, std::string_view command)
{
    if (m_state != ReplayState::Recording)
    {
        return;
    }
    m_bundle.events.push_back(FlightEvent{
        .frame = frame,
        .kind = FlightEventKind::Command,
        .pad_port1 = 0U,
        .key = {},
        .value = RedactFlightText(command, m_redaction),
    });
}

void FlightSession::RecordModReload(std::uint64_t frame, std::string_view detail)
{
    if (m_state != ReplayState::Recording)
    {
        return;
    }
    m_bundle.events.push_back(FlightEvent{
        .frame = frame,
        .kind = FlightEventKind::ModReload,
        .pad_port1 = 0U,
        .key = {},
        .value = RedactFlightText(detail, m_redaction),
    });
}

void FlightSession::RecordLocaleReload(std::uint64_t frame, std::string_view locale)
{
    if (m_state != ReplayState::Recording)
    {
        return;
    }
    m_bundle.events.push_back(FlightEvent{
        .frame = frame,
        .kind = FlightEventKind::LocaleReload,
        .pad_port1 = 0U,
        .key = {},
        .value = RedactFlightText(locale, m_redaction),
    });
}

void FlightSession::RecordSnapshotRestore(std::uint64_t frame, std::string_view marker)
{
    if (m_state != ReplayState::Recording)
    {
        return;
    }
    m_bundle.events.push_back(FlightEvent{
        .frame = frame,
        .kind = FlightEventKind::SnapshotRestore,
        .pad_port1 = 0U,
        .key = {},
        .value = RedactFlightText(marker, m_redaction),
    });
}

void FlightSession::RecordCheckpoint(std::uint64_t frame, std::uint64_t ram_hash,
                                     std::uint64_t vram_hash, std::uint64_t rng_hash)
{
    if (m_state != ReplayState::Recording)
    {
        return;
    }
    m_bundle.checkpoints.push_back(FlightCheckpoint{
        .frame = frame,
        .ram_hash = ram_hash,
        .vram_hash = vram_hash,
        .rng_hash = rng_hash,
    });
}

bool FlightSession::FinishRecording() noexcept
{
    return m_state == ReplayState::Recording && TransitionTo(ReplayState::Idle);
}

bool FlightSession::BeginReplay(FlightBundle bundle, const FlightSessionEnvelope& current_env,
                                FlightCompatibilityReport* report_out)
{
    if (m_state != ReplayState::Idle)
    {
        return false;
    }
    FlightCompatibilityReport report = ValidateFlightCompatibility(bundle.envelope, current_env);
    if (report_out != nullptr)
    {
        *report_out = report;
    }
    if (!report.compatible)
    {
        return false;
    }
    if (!TransitionTo(ReplayState::Replaying))
    {
        return false;
    }
    m_bundle = std::move(bundle);
    m_desync = {};
    m_event_cursor = 0U;
    m_checkpoint_cursor = 0U;
    return true;
}

void FlightSession::Reserve(std::size_t event_capacity, std::size_t checkpoint_capacity)
{
    m_bundle.events.reserve(event_capacity);
    m_bundle.checkpoints.reserve(checkpoint_capacity);
}

std::span<const FlightEvent> FlightSession::EventsForFrame(std::uint64_t frame) const noexcept
{
    if (m_state != ReplayState::Replaying)
    {
        return {};
    }
    const auto begin =
        std::ranges::lower_bound(m_bundle.events, frame, std::less<>{}, &FlightEvent::frame);
    const auto end = std::ranges::upper_bound(begin, m_bundle.events.end(), frame, std::less<>{},
                                              &FlightEvent::frame);
    if (begin == end)
    {
        return {};
    }
    return {&(*begin), static_cast<std::size_t>(end - begin)};
}

void FlightSession::ReplayFrame(std::uint64_t frame, const FlightReplayCallbacks& callbacks)
{
    if (m_state != ReplayState::Replaying)
    {
        return;
    }
    while (m_event_cursor < m_bundle.events.size() && m_bundle.events[m_event_cursor].frame < frame)
    {
        ++m_event_cursor;
    }
    while (m_event_cursor < m_bundle.events.size() &&
           m_bundle.events[m_event_cursor].frame == frame)
    {
        DispatchFlightEvent(m_bundle.events[m_event_cursor], callbacks);
        ++m_event_cursor;
    }
}

bool FlightSession::VerifyCheckpoint(std::uint64_t frame, std::uint64_t ram_hash,
                                     std::uint64_t vram_hash, std::uint64_t rng_hash)
{
    if (m_state == ReplayState::Diverged)
    {
        return false;
    }
    if (m_state != ReplayState::Replaying)
    {
        return true;
    }
    while (m_checkpoint_cursor < m_bundle.checkpoints.size() &&
           m_bundle.checkpoints[m_checkpoint_cursor].frame < frame)
    {
        ++m_checkpoint_cursor;
    }
    if (m_checkpoint_cursor >= m_bundle.checkpoints.size() ||
        m_bundle.checkpoints[m_checkpoint_cursor].frame != frame)
    {
        return true;
    }
    const FlightCheckpoint& expected = m_bundle.checkpoints[m_checkpoint_cursor++];
    if (expected.ram_hash != ram_hash)
    {
        m_desync = MakeDesync(frame, FlightHashDomain::Ram, expected.ram_hash, ram_hash);
    }
    else if (expected.vram_hash != vram_hash)
    {
        m_desync = MakeDesync(frame, FlightHashDomain::VRAM, expected.vram_hash, vram_hash);
    }
    else if (expected.rng_hash != rng_hash)
    {
        m_desync = MakeDesync(frame, FlightHashDomain::Rng, expected.rng_hash, rng_hash);
    }
    if (m_desync.diverged)
    {
        (void)TransitionTo(ReplayState::Diverged);
        return false;
    }
    return true;
}

void FlightSession::Stop() noexcept
{
    (void)TransitionTo(ReplayState::Idle);
}

bool ParseEnvelopeMetadata(const toml::table& root, FlightSessionEnvelope& out,
                           std::string& error_out)
{
    if (!ParseBuildSection(root, out.build, error_out))
    {
        return false;
    }
    if (const toml::table* disc = root["disc"].as_table(); disc != nullptr)
    {
        out.disc_sha256 = ReadStringField(*disc, "sha256");
        out.disc_id = ReadStringField(*disc, "id");
        out.active_profile = ReadStringField(*disc, "active_profile");
        out.replay_rules = ReadStringField(*disc, "replay_rules");
    }
    if (const toml::table* settings = root["settings"].as_table(); settings != nullptr)
    {
        for (const auto& [k, v] : *settings)
        {
            if (const auto s = v.value<std::string>())
            {
                out.initial_settings.emplace(std::string(k.str()), *s);
            }
        }
    }
    return true;
}

bool VerifyIntegritySection(const toml::table& root, const FlightSessionEnvelope& envelope,
                            std::string& error_out)
{
    const toml::table* integrity = root["integrity"].as_table();
    if (integrity == nullptr)
    {
        return true;
    }
    std::uint64_t expected_hash = 0U;
    if (!ParseHashHex(ReadStringField(*integrity, "envelope_fnv1a64"), expected_hash) ||
        expected_hash != ComputeFlightEnvelopeHash(envelope))
    {
        error_out = "flight envelope integrity hash mismatch";
        return false;
    }
    return true;
}

} // namespace runtime
