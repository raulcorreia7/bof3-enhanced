#include "engine/dev/dev_command_dispatch.h"

#include "engine/core/fs/fs.h"
#include "engine/core/text/strings.h"

#include <algorithm>
#include <charconv>
#include <format>
#include <utility>

namespace runtime
{
namespace
{

void Emit(ConsoleCommandContext& ctx, ConsoleSeverity sev, std::string text)
{
    if (ctx.out != nullptr)
    {
        ctx.out->push_back({sev, std::move(text)});
    }
}

bool ParseIntStrict(std::string_view s, int& out) noexcept
{
    if (s.empty())
    {
        return false;
    }
    int v = 0;
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (ec != std::errc{} || ptr != s.data() + s.size())
    {
        return false;
    }
    out = v;
    return true;
}

bool ParseU64Strict(std::string_view s, std::uint64_t& out) noexcept
{
    if (s.empty())
    {
        return false;
    }
    std::uint64_t v = 0U;
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (ec != std::errc{} || ptr != s.data() + s.size())
    {
        return false;
    }
    out = v;
    return true;
}

} // namespace

ConsoleRegistry BuildDevCommandRegistry(DevCommandCallbacks cb)
{
    ConsoleRegistry reg;
    auto shared = std::make_shared<DevCommandCallbacks>(std::move(cb));

    reg.Register({
        .name = "status",
        .usage = "status",
        .summary = "Print runtime status and active area",
        .category = "session",
        .complete = {},
        .run =
            [shared](ConsoleCommandContext& ctx)
        {
            if (shared->status)
            {
                Emit(ctx, ConsoleSeverity::Info, shared->status());
            }
            else
            {
                Emit(ctx, ConsoleSeverity::Warn, "status unavailable");
            }
        },
    });
    reg.Register({
        .name = "area",
        .usage = "area",
        .summary = "Alias for status",
        .category = "session",
        .complete = {},
        .run =
            [shared](ConsoleCommandContext& ctx)
        {
            if (shared->status)
            {
                Emit(ctx, ConsoleSeverity::Info, shared->status());
            }
            else
            {
                Emit(ctx, ConsoleSeverity::Warn, "area status unavailable");
            }
        },
    });
    reg.Register({
        .name = "telemetry",
        .usage = "telemetry",
        .summary = "Print JSON telemetry snapshot",
        .category = "session",
        .complete = {},
        .run =
            [shared](ConsoleCommandContext& ctx)
        {
            if (shared->telemetry)
            {
                Emit(ctx, ConsoleSeverity::Info, shared->telemetry());
            }
            else
            {
                Emit(ctx, ConsoleSeverity::Warn, "telemetry unavailable");
            }
        },
    });
    reg.Register({
        .name = "pause",
        .usage = "pause",
        .summary = "Pause emulation",
        .category = "session",
        .complete = {},
        .run =
            [shared](ConsoleCommandContext& ctx)
        {
            if (shared->set_paused)
            {
                shared->set_paused(true);
                Emit(ctx, ConsoleSeverity::Success, "paused");
            }
        },
    });
    reg.Register({
        .name = "resume",
        .usage = "resume",
        .summary = "Resume emulation",
        .category = "session",
        .complete = {},
        .run =
            [shared](ConsoleCommandContext& ctx)
        {
            if (shared->set_paused)
            {
                shared->set_paused(false);
                Emit(ctx, ConsoleSeverity::Success, "resumed");
            }
        },
    });
    reg.Register({
        .name = "reset",
        .usage = "reset",
        .summary = "Request soft reset",
        .category = "session",
        .complete = {},
        .run =
            [shared](ConsoleCommandContext& ctx)
        {
            if (shared->reset)
            {
                shared->reset();
                Emit(ctx, ConsoleSeverity::Success, "reset requested");
            }
        },
    });
    reg.Register({
        .name = "turbo",
        .usage = "turbo <1|2|4>",
        .summary = "Set turbo speed multiplier",
        .category = "session",
        .complete = {},
        .run =
            [shared](ConsoleCommandContext& ctx)
        {
            int factor = 0;
            if (ctx.args.size() < 2U || !ParseIntStrict(ctx.args[1], factor) || factor < 1 ||
                factor > 4)
            {
                Emit(ctx, ConsoleSeverity::Error, "usage: turbo <1|2|4>");
                return;
            }
            const int applied = shared->set_turbo ? shared->set_turbo(factor) : factor;
            Emit(ctx, ConsoleSeverity::Success, std::format("turbo set to {}x", applied));
        },
    });
    reg.Register({
        .name = "mute",
        .usage = "mute",
        .summary = "Mute audio output",
        .category = "audio",
        .complete = {},
        .run =
            [shared](ConsoleCommandContext& ctx)
        {
            if (shared->set_muted)
            {
                shared->set_muted(true);
                Emit(ctx, ConsoleSeverity::Success, "muted");
            }
        },
    });
    reg.Register({
        .name = "unmute",
        .usage = "unmute",
        .summary = "Unmute audio output",
        .category = "audio",
        .complete = {},
        .run =
            [shared](ConsoleCommandContext& ctx)
        {
            if (shared->set_muted)
            {
                shared->set_muted(false);
                Emit(ctx, ConsoleSeverity::Success, "unmuted");
            }
        },
    });
    reg.Register({
        .name = "volume",
        .usage = "volume <0..100>",
        .summary = "Set master audio volume percentage",
        .category = "audio",
        .complete = {},
        .run =
            [shared](ConsoleCommandContext& ctx)
        {
            int pct = 100;
            if (ctx.args.size() < 2U || !ParseIntStrict(ctx.args[1], pct))
            {
                Emit(ctx, ConsoleSeverity::Error, "usage: volume <0..100>");
                return;
            }
            pct = std::clamp(pct, 0, 100);
            if (shared->set_volume)
            {
                shared->set_volume(static_cast<float>(pct) / 100.0F);
            }
            Emit(ctx, ConsoleSeverity::Success, std::format("volume set to {}%", pct));
        },
    });
    reg.Register({
        .name = "preset",
        .usage = "preset <vanilla|enhanced|smooth|diorama|modern-hd>",
        .summary = "Apply visual look preset",
        .category = "video",
        .complete = {},
        .run =
            [shared](ConsoleCommandContext& ctx)
        {
            if (ctx.args.size() < 2U)
            {
                Emit(ctx, ConsoleSeverity::Error,
                     "usage: preset <vanilla|enhanced|smooth|diorama|modern-hd>");
                return;
            }
            const bool ok = !shared->set_preset || shared->set_preset(ctx.args[1]);
            Emit(ctx, ok ? ConsoleSeverity::Success : ConsoleSeverity::Error,
                 std::format("preset: {}", ctx.args[1]));
        },
    });
    reg.Register({
        .name = "aspect",
        .usage = "aspect <4:3|16:9|16:10|21:9|32:9|auto>",
        .summary = "Set display aspect ratio",
        .category = "video",
        .complete = {},
        .run =
            [shared](ConsoleCommandContext& ctx)
        {
            if (ctx.args.size() < 2U)
            {
                Emit(ctx, ConsoleSeverity::Error, "usage: aspect <4:3|16:9|16:10|21:9|32:9|auto>");
                return;
            }
            const bool ok = !shared->set_aspect || shared->set_aspect(ctx.args[1]);
            Emit(ctx, ok ? ConsoleSeverity::Success : ConsoleSeverity::Error,
                 std::format("aspect: {}", ctx.args[1]));
        },
    });
    reg.Register({
        .name = "qsave",
        .usage = "qsave <0..3>",
        .summary = "Save quick state to slot",
        .category = "session",
        .complete = {},
        .run =
            [shared](ConsoleCommandContext& ctx)
        {
            int slot = 0;
            if (ctx.args.size() < 2U || !ParseIntStrict(ctx.args[1], slot))
            {
                Emit(ctx, ConsoleSeverity::Error, "usage: qsave <0..3>");
                return;
            }
            const int rc = shared->quick_save ? shared->quick_save(slot) : 0;
            Emit(ctx, rc == 1 ? ConsoleSeverity::Success : ConsoleSeverity::Warn,
                 std::format("qsave slot {} -> {}", slot, rc));
        },
    });
    reg.Register({
        .name = "qload",
        .usage = "qload <0..3>",
        .summary = "Load quick state from slot",
        .category = "session",
        .complete = {},
        .run =
            [shared](ConsoleCommandContext& ctx)
        {
            int slot = 0;
            if (ctx.args.size() < 2U || !ParseIntStrict(ctx.args[1], slot))
            {
                Emit(ctx, ConsoleSeverity::Error, "usage: qload <0..3>");
                return;
            }
            const int rc = shared->quick_load ? shared->quick_load(slot) : 0;
            Emit(ctx, rc == 1 ? ConsoleSeverity::Success : ConsoleSeverity::Warn,
                 std::format("qload slot {} -> {}", slot, rc));
        },
    });
    reg.Register({
        .name = "stage",
        .usage = "stage <area|encounter|room> <id>",
        .summary = "Stage a field area, scripted encounter, or Dev Room subroom",
        .category = "dev",
        .dev_only = true,
        .complete = {},
        .run =
            [shared](ConsoleCommandContext& ctx)
        {
            int id = -1;
            if (ctx.args.size() < 3U || !ParseIntStrict(ctx.args[2], id))
            {
                Emit(ctx, ConsoleSeverity::Error, "usage: stage <area|encounter|room> <id>");
                return;
            }
            const std::string kind = core::LowerAscii(ctx.args[1]);
            bool ok = false;
            if (kind == "area" && shared->stage_area)
            {
                ok = shared->stage_area(id);
            }
            else if (kind == "encounter" && shared->stage_encounter)
            {
                ok = shared->stage_encounter(id);
            }
            else if (kind == "room" && shared->stage_room)
            {
                ok = shared->stage_room(id);
            }
            Emit(ctx, ok ? ConsoleSeverity::Success : ConsoleSeverity::Error,
                 std::format("stage {} {} -> {}", kind, id, ok ? "ok" : "failed"));
        },
    });
    reg.Register({
        .name = "shot",
        .usage = "shot [tag]",
        .summary = "Capture a screenshot with optional tag",
        .category = "dev",
        .complete = {},
        .run =
            [shared](ConsoleCommandContext& ctx)
        {
            const std::string_view tag =
                ctx.args.size() < 2U ? std::string_view{"dev"} : std::string_view{ctx.args[1]};
            const bool ok = shared->take_shot && shared->take_shot(tag);
            Emit(ctx, ok ? ConsoleSeverity::Success : ConsoleSeverity::Warn,
                 std::format("shot {} -> {}", tag, ok ? "ok" : "unavailable"));
        },
    });
    return reg;
}

bool ParseDevScriptText(std::string_view text, std::vector<DevScriptStep>& out, std::string& error)
{
    out.clear();
    error.clear();
    std::uint64_t pending_wait = 0U;
    std::size_t line_no = 0U;
    std::size_t pos = 0U;
    while (pos <= text.size())
    {
        ++line_no;
        const std::size_t nl = text.find('\n', pos);
        std::string_view line =
            nl == std::string_view::npos ? text.substr(pos) : text.substr(pos, nl - pos);
        if (const std::size_t hash = line.find('#'); hash != std::string_view::npos)
        {
            line = line.substr(0U, hash);
        }
        line = core::string::TrimAscii(line);
        if (!line.empty())
        {
            const auto tokens = ConsoleRegistry::Tokenize(line);
            if (!tokens.empty() && core::LowerAscii(tokens[0]) == "wait")
            {
                std::uint64_t vblanks = 0U;
                if (tokens.size() != 2U || !ParseU64Strict(tokens[1], vblanks))
                {
                    error = std::format("line {}: wait expects an integer VBlank count", line_no);
                    return false;
                }
                pending_wait += vblanks;
            }
            else
            {
                out.push_back({.wait_vblanks = pending_wait, .command = std::string(line)});
                pending_wait = 0U;
            }
        }
        if (nl == std::string_view::npos)
        {
            break;
        }
        pos = nl + 1U;
    }
    return true;
}

bool LoadDevScript(const std::filesystem::path& path, std::vector<DevScriptStep>& out,
                   std::string& error)
{
    const auto bytes = core::fs::ReadFileBytes(path);
    if (!bytes)
    {
        error = std::format("unable to open dev script: {}", path.string());
        return false;
    }
    const std::string_view text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    return ParseDevScriptText(text, out, error);
}

namespace
{
std::string EscapeJsonString(std::string_view text)
{
    std::string out;
    out.reserve(text.size() + 4U);
    for (const char ch : text)
    {
        switch (ch)
        {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (static_cast<unsigned char>(ch) >= 0x20U)
            {
                out.push_back(ch);
            }
            break;
        }
    }
    return out;
}

std::string_view SeverityName(ConsoleSeverity sev) noexcept
{
    switch (sev)
    {
    case ConsoleSeverity::Success:
        return "success";
    case ConsoleSeverity::Warn:
        return "warn";
    case ConsoleSeverity::Error:
        return "error";
    case ConsoleSeverity::Info:
    default:
        return "info";
    }
}

bool ExtractJsonStringField(std::string_view json, std::string_view key, std::string& value_out)
{
    const std::string needle = std::format("\"{}\"", key);
    std::size_t pos = json.find(needle);
    if (pos == std::string_view::npos)
    {
        return false;
    }
    pos = json.find(':', pos + needle.size());
    if (pos == std::string_view::npos)
    {
        return false;
    }
    pos = json.find('"', pos + 1U);
    if (pos == std::string_view::npos)
    {
        return false;
    }
    ++pos;
    std::string decoded;
    while (pos < json.size())
    {
        const char ch = json[pos++];
        if (ch == '\\' && pos < json.size())
        {
            const char esc = json[pos++];
            switch (esc)
            {
            case 'n':
                decoded.push_back('\n');
                break;
            case 'r':
                decoded.push_back('\r');
                break;
            case 't':
                decoded.push_back('\t');
                break;
            default:
                decoded.push_back(esc);
                break;
            }
            continue;
        }
        if (ch == '"')
        {
            value_out = std::move(decoded);
            return true;
        }
        decoded.push_back(ch);
    }
    return false;
}
} // namespace

bool ParseDevIpcLine(std::string_view line, std::string& id_out, std::string& cmd_out,
                     std::string& error_out)
{
    id_out.clear();
    cmd_out.clear();
    error_out.clear();
    const std::string_view trimmed = core::string::TrimAscii(line);
    if (trimmed.empty())
    {
        error_out = "empty ipc line";
        return false;
    }
    if (trimmed.front() == '{')
    {
        if (trimmed.back() != '}')
        {
            error_out = "unterminated json object";
            return false;
        }
        (void)ExtractJsonStringField(trimmed, "id", id_out);
        if (!ExtractJsonStringField(trimmed, "cmd", cmd_out) ||
            core::string::TrimAscii(cmd_out).empty())
        {
            error_out = "missing non-empty \"cmd\" field";
            return false;
        }
        return true;
    }
    cmd_out = std::string(trimmed);
    return true;
}

std::string FormatDevIpcReply(std::string_view id, bool ok, std::span<const ConsoleLine> lines)
{
    std::string out = std::format("{{\"id\":\"{}\",\"ok\":{},\"lines\":[", EscapeJsonString(id),
                                  ok ? "true" : "false");
    for (std::size_t i = 0U; i < lines.size(); ++i)
    {
        if (i > 0U)
        {
            out.push_back(',');
        }
        out += std::format("{{\"severity\":\"{}\",\"text\":\"{}\"}}",
                           SeverityName(lines[i].severity), EscapeJsonString(lines[i].text));
    }
    out += "]}";
    return out;
}

std::string FormatDevReportJson(std::int64_t final_vblank,
                                std::span<const DevCommandRecord> records)
{
    std::size_t errors = 0U;
    for (const auto& rec : records)
    {
        if (!rec.ok)
        {
            ++errors;
        }
    }
    std::string out =
        std::format("{{\"schema\":1,\"final_vblank\":{},\"total\":{},\"errors\":{},\"commands\":[",
                    final_vblank, records.size(), errors);
    for (std::size_t i = 0U; i < records.size(); ++i)
    {
        const auto& rec = records[i];
        if (i > 0U)
        {
            out.push_back(',');
        }
        out += std::format("{{\"vblank\":{},\"id\":\"{}\",\"cmd\":\"{}\",\"ok\":{},\"lines\":[",
                           rec.vblank, EscapeJsonString(rec.id), EscapeJsonString(rec.command),
                           rec.ok ? "true" : "false");
        for (std::size_t j = 0U; j < rec.lines.size(); ++j)
        {
            if (j > 0U)
            {
                out.push_back(',');
            }
            out += std::format("{{\"severity\":\"{}\",\"text\":\"{}\"}}",
                               SeverityName(rec.lines[j].severity),
                               EscapeJsonString(rec.lines[j].text));
        }
        out += "]}";
    }
    out += "]}\n";
    return out;
}

} // namespace runtime
