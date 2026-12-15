#include "base/fs.h"
#include "base/os.h"
#include "runtime/diagnostics/crash.h"

#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>
#ifdef BOF3_PK4
#include <zip.h>
#endif

namespace engine
{
namespace
{

constexpr std::size_t kHexPtrWidth = sizeof(std::uintptr_t) * 2U;
constexpr std::size_t kHexBase = 16U;
constexpr std::string_view kSymbolsMarker = "\nSymbols:\n";

struct ParsedBacktrace
{
    std::string build_id;
    std::uintptr_t module_base = 0U;
    std::string executable;
    std::vector<std::uintptr_t> stack;
    bool has_symbols = false;
    std::size_t symbols_pos = std::string::npos;
};

std::string_view TrimLineEnd(std::string_view line) noexcept
{
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t'))
    {
        line.remove_suffix(1U);
    }
    return line;
}

bool ParseHexUintPtr(std::string_view text, std::uintptr_t& out) noexcept
{
    text = TrimLineEnd(text);
    if (text.starts_with("0x") || text.starts_with("0X"))
    {
        text.remove_prefix(2U);
    }
    if (text.empty())
    {
        return false;
    }
    const auto [end, ec] =
        std::from_chars(text.data(), text.data() + text.size(), out, static_cast<int>(kHexBase));
    return ec == std::errc{} && end == text.data() + text.size();
}

void ParseBacktraceHeaderLine(std::string_view line, ParsedBacktrace& out)
{
    if (line.starts_with("build_id: "))
    {
        out.build_id = std::string(line.substr(std::string_view("build_id: ").size()));
    }
    else if (line.starts_with("module_base: "))
    {
        std::uintptr_t base = 0U;
        if (ParseHexUintPtr(line.substr(std::string_view("module_base: ").size()), base))
        {
            out.module_base = base;
        }
    }
    else if (line.starts_with("executable: "))
    {
        out.executable = std::string(line.substr(std::string_view("executable: ").size()));
    }
}

template <typename Fn> void ForEachLine(std::string_view text, Fn&& fn)
{
    std::size_t pos = 0U;
    while (pos < text.size())
    {
        const std::size_t nl = text.find('\n', pos);
        const std::size_t end = (nl == std::string_view::npos) ? text.size() : nl;
        if (!fn(TrimLineEnd(text.substr(pos, end - pos))))
        {
            break;
        }
        pos = (nl == std::string_view::npos) ? text.size() : (nl + 1U);
    }
}

ParsedBacktrace ParseBacktraceText(std::string_view text)
{
    ParsedBacktrace out{};
    const std::size_t sym_pos = text.find(kSymbolsMarker);
    if (sym_pos != std::string_view::npos)
    {
        out.has_symbols = true;
        out.symbols_pos = sym_pos + 1U;
        text = text.substr(0U, sym_pos);
    }
    const std::size_t stack_pos = text.find("\nStack:\n");
    const std::string_view header =
        (stack_pos == std::string_view::npos) ? text : text.substr(0U, stack_pos);
    ForEachLine(header,
                [&out](std::string_view line)
                {
                    ParseBacktraceHeaderLine(line, out);
                    return true;
                });
    if (stack_pos != std::string_view::npos)
    {
        ForEachLine(text.substr(stack_pos + std::string_view("\nStack:\n").size()),
                    [&out](std::string_view line)
                    {
                        if (line.empty())
                        {
                            return false;
                        }
                        if (std::uintptr_t addr = 0U; ParseHexUintPtr(line, addr))
                        {
                            out.stack.push_back(addr);
                        }
                        return true;
                    });
    }
    return out;
}

std::string FormatSymbolizedSection(std::span<const core::SymbolizedFrame> frames)
{
    std::string out = "Symbols:\n";
    for (std::size_t i = 0; i < frames.size(); ++i)
    {
        const core::SymbolizedFrame& f = frames[i];
        if (f.resolved)
        {
            out += std::format("#{:02} {} + 0x{:x} [0x{:0{}x}]\n", i, f.symbol, f.offset, f.address,
                               kHexPtrWidth);
        }
        else
        {
            out += std::format("#{:02} [0x{:0{}x}]\n", i, f.address, kHexPtrWidth);
        }
    }
    return out;
}

std::filesystem::path ResolveBundleBacktracePath(const std::filesystem::path& path)
{
    std::error_code ec;
    if (std::filesystem::is_directory(path, ec))
    {
        return path / "backtrace.txt";
    }
    return path;
}

std::filesystem::path ResolveSymbolBinaryPath(const std::filesystem::path& binary_override,
                                              std::string_view recorded_exe)
{
    if (!binary_override.empty())
    {
        return binary_override;
    }
    std::error_code ec;
    if (!recorded_exe.empty() && std::filesystem::exists(std::filesystem::path(recorded_exe), ec))
    {
        return {recorded_exe};
    }
    const core::ProcessBinaryInfo self = core::ReadProcessBinaryInfo();
    return {self.executable_path};
}

void SetStatusOut(std::string* status_out, std::string_view msg)
{
    if (status_out != nullptr)
    {
        *status_out = msg;
    }
}

bool WriteSymbolizedBacktrace(const std::filesystem::path& bt_path, std::string text,
                              const ParsedBacktrace& parsed, const core::SymbolizeResult& res,
                              std::string* status_out)
{
    if (parsed.has_symbols)
    {
        text.resize(parsed.symbols_pos);
    }
    else if (!text.ends_with("\n\n"))
    {
        text += text.ends_with('\n') ? "\n" : "\n\n";
    }
    text += FormatSymbolizedSection(res.frames);
    const std::span<const std::uint8_t> out_bytes(
        reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
    if (!core::WriteFileAtomic(bt_path, out_bytes, status_out))
    {
        return false;
    }
    SetStatusOut(status_out, "ok");
    return true;
}

bool CanAutoSymbolizePending(const std::filesystem::path& bt_path,
                             std::string_view expected_build_id)
{
    const std::optional<std::vector<std::uint8_t>> bytes = core::ReadFileBytes(bt_path);
    if (!bytes)
    {
        return false;
    }
    const ParsedBacktrace parsed = ParseBacktraceText(
        std::string_view(reinterpret_cast<const char*>(bytes->data()), bytes->size()));
    return !parsed.has_symbols && parsed.build_id == expected_build_id;
}

}

bool SymbolizeCrashBundle(const std::filesystem::path& bundle_or_backtrace,
                          const std::filesystem::path& binary_override, std::string* status_out)
{
    const std::filesystem::path bt_path = ResolveBundleBacktracePath(bundle_or_backtrace);
    const std::optional<std::vector<std::uint8_t>> bytes = core::ReadFileBytes(bt_path, status_out);
    if (!bytes)
    {
        return false;
    }
    std::string text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    const ParsedBacktrace parsed = ParseBacktraceText(text);
    if (parsed.has_symbols && binary_override.empty())
    {
        SetStatusOut(status_out, "already symbolized");
        return true;
    }
    if (parsed.stack.empty())
    {
        SetStatusOut(status_out, "no stack addresses in backtrace.txt");
        return false;
    }
    const std::filesystem::path binary =
        ResolveSymbolBinaryPath(binary_override, parsed.executable);
    const core::SymbolizeResult res =
        core::SymbolizeAddressesPlatform(binary, parsed.build_id, parsed.module_base, parsed.stack);
    if (!res.supported || !res.ok)
    {
        SetStatusOut(status_out, res.status);
        return false;
    }
    return WriteSymbolizedBacktrace(bt_path, std::move(text), parsed, res, status_out);
}

std::size_t SymbolizePendingCrashBundles(const std::filesystem::path& crash_root,
                                         std::string_view expected_build_id,
                                         const std::filesystem::path& binary_path)
{
    if (crash_root.empty() || expected_build_id.empty())
    {
        return 0U;
    }
    std::error_code ec;
    std::size_t decoded = 0U;
    for (const auto& entry : std::filesystem::directory_iterator(crash_root, ec))
    {
        if (!entry.is_directory(ec))
        {
            continue;
        }
        const std::string name = entry.path().filename().string();
        if (!name.starts_with("crash-"))
        {
            continue;
        }
        const std::filesystem::path bt_path = entry.path() / "backtrace.txt";
        if (!CanAutoSymbolizePending(bt_path, expected_build_id))
        {
            continue;
        }
        if (SymbolizeCrashBundle(entry.path(), binary_path, nullptr))
        {
            ++decoded;
        }
    }
    return decoded;
}

namespace
{
#ifdef BOF3_PK4
constexpr std::array<std::string_view, 3> kShareTextWhitelist = {
    "backtrace.txt",
    "input.txt",
    "log.txt",
};

void ReplaceAll(std::string& text, std::string_view needle, std::string_view repl)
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

bool IsPathTokenChar(char c) noexcept
{
    return c != ' ' && c != '\t' && c != '\r' && c != '\n' && c != '"' && c != '\'' && c != ')' &&
           c != ']' && c != ',' && c != ';';
}

bool IsAbsolutePathStart(std::string_view text, std::size_t i) noexcept
{
    if (text[i] == '/')
    {
        return i == 0U || text[i - 1U] == ' ' || text[i - 1U] == '"' || text[i - 1U] == '\'' ||
               text[i - 1U] == '\n' || text[i - 1U] == '=';
    }
    const bool drive_letter =
        (text[i] >= 'A' && text[i] <= 'Z') || (text[i] >= 'a' && text[i] <= 'z');
    return drive_letter && i + 2U < text.size() && text[i + 1U] == ':' &&
           (text[i + 2U] == '\\' || text[i + 2U] == '/');
}

void RedactUnrestrictedPaths(std::string& text)
{
    std::size_t i = 0U;
    while (i + 1U < text.size())
    {
        if (!IsAbsolutePathStart(text, i))
        {
            ++i;
            continue;
        }
        std::size_t end = i;
        while (end < text.size() && IsPathTokenChar(text[end]))
        {
            ++end;
        }
        const std::string_view tok(text.data() + i, end - i);
        const bool has_sep =
            tok.find('/') != std::string_view::npos || tok.find('\\') != std::string_view::npos;
        if (tok.size() > 1U && has_sep && tok.find('<') == std::string_view::npos)
        {
            constexpr std::string_view kRedacted = "<PATH>";
            text.replace(i, end - i, kRedacted);
            i += kRedacted.size();
            continue;
        }
        i = end;
    }
}

CrashSharePaths ResolveSharePaths(const CrashSharePaths& in)
{
    CrashSharePaths out = in;
    if (out.home_dir.empty())
    {
        if (const char* env_home = core::GetEnv("HOME"); env_home != nullptr && *env_home != '\0')
        {
            out.home_dir = env_home;
        }
        else if (const char* env_prof = core::GetEnv("USERPROFILE");
                 env_prof != nullptr && *env_prof != '\0')
        {
            out.home_dir = env_prof;
        }
    }
    if (out.user_name.empty())
    {
        if (const char* env_user = core::GetEnv("USER"); env_user != nullptr && *env_user != '\0')
        {
            out.user_name = env_user;
        }
        else if (const char* env_uname = core::GetEnv("USERNAME");
                 env_uname != nullptr && *env_uname != '\0')
        {
            out.user_name = env_uname;
        }
    }
    return out;
}

std::string SanitizeShareText(std::string text, const CrashSharePaths& paths, bool strip_mod_logs)
{
    if (strip_mod_logs)
    {
        std::string filtered;
        filtered.reserve(text.size());
        std::size_t pos = 0U;
        while (pos < text.size())
        {
            const std::size_t nl = text.find('\n', pos);
            const std::size_t end = nl == std::string::npos ? text.size() : nl + 1U;
            const std::string_view line(text.data() + pos, end - pos);
            const bool is_mod = line.find(" mod ") != std::string_view::npos ||
                                line.find(" mods ") != std::string_view::npos ||
                                line.find(" luau ") != std::string_view::npos ||
                                line.find(" script ") != std::string_view::npos;
            if (!is_mod)
            {
                filtered.append(line);
            }
            pos = end;
        }
        text = std::move(filtered);
    }
    const std::array<std::pair<std::string_view, std::string_view>, 6> pairs = {{
        {paths.crash_root, "<CRASHES>"},
        {paths.disc_path, "<DISC>"},
        {paths.data_dir, "<DATA>"},
        {paths.exe_dir, "<APP>"},
        {paths.home_dir, "<HOME>"},
        {paths.user_name, "<USER>"},
    }};
    for (const auto& [needle, repl] : pairs)
    {
        ReplaceAll(text, needle, repl);
    }
    RedactUnrestrictedPaths(text);
    return text;
}

std::string ExtractHeaderField(std::string_view bt, std::string_view key,
                               std::string_view fallback = "unknown")
{
    std::size_t pos = 0U;
    while (pos < bt.size())
    {
        const std::size_t nl = bt.find('\n', pos);
        const std::size_t end = nl == std::string_view::npos ? bt.size() : nl;
        std::string_view line = bt.substr(pos, end - pos);
        if (!line.empty() && line.back() == '\r')
        {
            line.remove_suffix(1U);
        }
        if (line.starts_with(key))
        {
            return std::string(line.substr(key.size()));
        }
        pos = nl == std::string_view::npos ? bt.size() : nl + 1U;
    }
    return std::string(fallback);
}

std::string ComputeReplayableValue(std::string_view history, std::string_view start,
                                   std::string_view source_kind)
{
    if (history == "truncated" || start == "restored" || source_kind == "mixed")
    {
        return "false";
    }
    if (history == "complete" && start == "boot" &&
        (source_kind == "cue" || source_kind == "bin" || source_kind == "dir"))
    {
        return "true";
    }
    return "unknown";
}

std::string EscapeTomlString(std::string_view raw)
{
    std::string out;
    out.reserve(raw.size());
    for (const char ch : raw)
    {
        if (ch == '\\' || ch == '"')
        {
            out.push_back('\\');
            out.push_back(ch);
        }
        else if (ch != '\r' && ch != '\n')
        {
            out.push_back(ch);
        }
    }
    return out;
}

std::string BuildReportToml(std::string_view bt, std::string_view replayable)
{
    return std::format("[build]\n"
                       "commit = \"{}\"\n"
                       "build_id = \"{}\"\n"
                       "build_type = \"{}\"\n"
                       "compiler = \"{}\"\n"
                       "image_id = \"{}\"\n\n"
                       "[source]\n"
                       "kind = \"{}\"\n"
                       "asset_fingerprint = \"{}\"\n\n"
                       "[session]\n"
                       "vsync = \"{}\"\n"
                       "vanilla = \"{}\"\n"
                       "fast_cd_load = \"{}\"\n"
                       "rng_mode = \"{}\"\n"
                       "history = \"{}\"\n"
                       "start = \"{}\"\n"
                       "replayable = {}\n",
                       EscapeTomlString(ExtractHeaderField(bt, "commit: ")),
                       EscapeTomlString(ExtractHeaderField(bt, "build_id: ")),
                       EscapeTomlString(ExtractHeaderField(bt, "build_type: ")),
                       EscapeTomlString(ExtractHeaderField(bt, "compiler: ")),
                       EscapeTomlString(ExtractHeaderField(bt, "image_id: ", "0")),
                       EscapeTomlString(ExtractHeaderField(bt, "source_kind: ")),
                       EscapeTomlString(ExtractHeaderField(bt, "asset_fingerprint: ")),
                       EscapeTomlString(ExtractHeaderField(bt, "vsync: ", "0")),
                       EscapeTomlString(ExtractHeaderField(bt, "vanilla: ", "false")),
                       EscapeTomlString(ExtractHeaderField(bt, "fast_cd_load: ", "false")),
                       EscapeTomlString(ExtractHeaderField(bt, "rng_mode: ", "original")),
                       EscapeTomlString(ExtractHeaderField(bt, "history: ")),
                       EscapeTomlString(ExtractHeaderField(bt, "start: ")),
                       replayable == "unknown" ? std::string("\"unknown\"")
                                               : std::string(replayable));
}

std::string BuildShareReadme(std::string_view bt, std::string_view replayable)
{
    const std::string vsync = ExtractHeaderField(bt, "vsync: ", "0");
    const std::string vanilla = ExtractHeaderField(bt, "vanilla: ", "false");
    const std::string fast_cd = ExtractHeaderField(bt, "fast_cd_load: ", "false");
    const std::string rng = ExtractHeaderField(bt, "rng_mode: ", "original");
    std::string cmd = "bof3-enhanced --disc <YOUR DISC> --headless --input input.txt --frames ";
    cmd += vsync;
    if (vanilla == "true")
    {
        cmd += " --vanilla";
    }
    if (fast_cd == "true")
    {
        cmd += " --fast-cd-load";
    }
    cmd += " --rng-mode ";
    cmd += rng;

    std::string note;
    if (replayable == "true")
    {
        note = "Replay from boot is possible with a matching disc image.\n";
    }
    else if (replayable == "false")
    {
        note = "Replay from boot is NOT possible for this report (history truncated, timeline "
               "restored mid-run, or mixed source directory).\n";
    }
    else
    {
        note = "Replay from boot availability is unknown (missing session metadata).\n";
    }
    return "Sanitized offline crash report (no saves, snapshots, disc bytes, or private "
           "paths).\n\n" +
           note + "\nPortable command:\n  " + cmd + "\n";
}

bool AddZipTextEntry(zip_t* archive, const char* name, std::string text,
                     std::vector<std::string>& storage)
{
    storage.push_back(std::move(text));
    const std::string& owned = storage.back();
    zip_source_t* src = zip_source_buffer(archive, owned.data(), owned.size(), 0);
    if (src == nullptr)
    {
        return false;
    }
    if (zip_file_add(archive, name, src, ZIP_FL_OVERWRITE | ZIP_FL_ENC_UTF_8) < 0)
    {
        zip_source_free(src);
        return false;
    }
    return true;
}
#endif

bool IsRegularNonSymlink(const std::filesystem::path& path) noexcept
{
    std::error_code ec;
    const auto st = std::filesystem::symlink_status(path, ec);
    return !ec && std::filesystem::is_regular_file(st);
}

#ifdef BOF3_PK4
bool PopulateShareZipEntries(zip_t* archive, const std::filesystem::path& bundle_dir,
                             const CrashSharePaths& resolved, std::vector<std::string>& storage)
{
    std::string raw_bt;
    bool ok = true;
    for (const std::string_view name : kShareTextWhitelist)
    {
        const std::filesystem::path src_path = bundle_dir / name;
        if (!IsRegularNonSymlink(src_path))
        {
            continue;
        }
        const auto bytes = core::ReadFileBytes(src_path, nullptr);
        if (!bytes)
        {
            continue;
        }
        std::string text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
        if (name == "backtrace.txt")
        {
            raw_bt = text;
        }
        ok = ok && AddZipTextEntry(archive, std::string(name).c_str(),
                                   SanitizeShareText(std::move(text), resolved, name == "log.txt"),
                                   storage);
    }
    const std::string replayable = ComputeReplayableValue(
        ExtractHeaderField(raw_bt, "history: "), ExtractHeaderField(raw_bt, "start: "),
        ExtractHeaderField(raw_bt, "source_kind: "));
    ok =
        ok && AddZipTextEntry(archive, "report.toml", BuildReportToml(raw_bt, replayable), storage);
    return ok &&
           AddZipTextEntry(archive, "README.txt", BuildShareReadme(raw_bt, replayable), storage);
}
#endif

bool IsPendingCrashBundle(const std::filesystem::path& bundle_path) noexcept
{
    std::error_code ec;
    const auto st = std::filesystem::symlink_status(bundle_path, ec);
    if (ec || !std::filesystem::is_directory(st))
    {
        return false;
    }
    if (!bundle_path.filename().string().starts_with("crash-"))
    {
        return false;
    }
    const std::filesystem::path zip_path = bundle_path.string() + ".share.zip";
    return !std::filesystem::exists(zip_path, ec) &&
           IsRegularNonSymlink(bundle_path / "backtrace.txt");
}
}

bool BuildCrashShareZip(const std::filesystem::path& bundle_dir, const CrashSharePaths& paths,
                        std::filesystem::path* out_zip)
{
#ifndef BOF3_PK4
    (void)bundle_dir;
    (void)paths;
    (void)out_zip;
    return false;
#else
    std::error_code ec;
    if (bundle_dir.empty() || !std::filesystem::is_directory(bundle_dir, ec) ||
        std::filesystem::is_symlink(bundle_dir, ec))
    {
        return false;
    }
    const std::filesystem::path target = bundle_dir.string() + ".share.zip";
    const std::filesystem::path tmp = target.string() + ".tmp";
    std::filesystem::remove(tmp, ec);

    int zip_err = 0;
    zip_t* archive = zip_open(tmp.string().c_str(), ZIP_CREATE | ZIP_TRUNCATE, &zip_err);
    if (archive == nullptr)
    {
        return false;
    }
    std::vector<std::string> storage;
    storage.reserve(kShareTextWhitelist.size() + 2U);
    const bool ok = PopulateShareZipEntries(archive, bundle_dir, ResolveSharePaths(paths), storage);
    if (!ok || zip_close(archive) != 0)
    {
        zip_discard(archive);
        std::filesystem::remove(tmp, ec);
        return false;
    }
    if (!core::ReplaceFileAtomicPlatform(tmp, target, nullptr))
    {
        std::filesystem::remove(tmp, ec);
        return false;
    }
    if (out_zip != nullptr)
    {
        *out_zip = target;
    }
    return true;
#endif
}

std::filesystem::path ShareLatestPendingCrashBundle(const std::filesystem::path& crash_root,
                                                    const CrashSharePaths& paths)
{
    if (crash_root.empty())
    {
        return {};
    }
    std::error_code ec;
    std::filesystem::path latest_bundle;
    std::filesystem::file_time_type latest_time{};
    for (const auto& entry : std::filesystem::directory_iterator(crash_root, ec))
    {
        if (!IsPendingCrashBundle(entry.path()))
        {
            continue;
        }
        const auto mtime = std::filesystem::last_write_time(entry.path() / "backtrace.txt", ec);
        if (!ec && (latest_bundle.empty() || mtime > latest_time))
        {
            latest_bundle = entry.path();
            latest_time = mtime;
        }
    }
    std::filesystem::path written;
    if (!latest_bundle.empty() && BuildCrashShareZip(latest_bundle, paths, &written))
    {
        return written;
    }
    return {};
}

}
