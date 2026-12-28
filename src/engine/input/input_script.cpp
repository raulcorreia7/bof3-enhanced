#include "compat/psx/pad/pad_bits.h"
#include "engine/core/log/log.h"
#include "engine/core/math/math.h"
#include "engine/core/text/strings.h"
#include "engine/input/keybindings.h"
#include "engine/settings/cheat_settings.h"
#include "engine/settings/options.h"
#include "engine/settings/settings_table.h"
#include "sdk/runtime/gameplay.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <iterator>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace runtime
{
namespace
{

constexpr int kDecimalBase = 10;
constexpr std::int64_t kMaxRouteVBlanks = 1'000'000'000;
constexpr std::uint16_t kAllButtons = std::numeric_limits<std::uint16_t>::max();

[[nodiscard]] std::int64_t SaturatingAdd(std::int64_t a, std::int64_t b) noexcept
{
    if (b > 0 && a > std::numeric_limits<std::int64_t>::max() - b)
    {
        return std::numeric_limits<std::int64_t>::max();
    }
    if (b < 0 && a < std::numeric_limits<std::int64_t>::min() - b)
    {
        return std::numeric_limits<std::int64_t>::min();
    }
    return a + b;
}

bool ParseExact(std::string_view text, auto& value, int base)
{
    const char* begin = text.data();
    const char* end = begin + text.size();
    const auto [ptr, ec] = std::from_chars(begin, end, value, base);
    return ec == std::errc{} && ptr == end;
}

using Words = std::span<const std::string_view>;

struct RouteParser
{
    InputScript& script;
    std::size_t line = 0;
    std::string error;

    bool Fail(std::string message)
    {
        error = std::move(message);
        return false;
    }

    bool Add(RouteStatement statement)
    {
        if (script.steps.empty())
        {
            return Fail("internal error: route statement added before any step");
        }
        statement.line = line;
        statement.step = script.steps.size() - 1;
        script.statements.push_back(statement);
        return true;
    }

    bool Buttons(Words& words, std::uint16_t& mask)
    {
        mask = 0;
        while (!words.empty())
        {
            const std::string_view word = words.front();
            std::uint16_t bit = word == "all" ? kAllButtons : std::uint16_t{0};
            for (std::size_t i = 0; i < kPadButtonCount && bit == 0; ++i)
            {
                const auto button = static_cast<PadButton>(i);
                bit = PadButtonName(button) == word
                          ? psx::detail::FromPsyqMask(static_cast<std::uint16_t>(1U << i))
                          : std::uint16_t{0};
            }
            if (bit == 0)
            {
                break;
            }
            mask = static_cast<std::uint16_t>(mask | bit);
            words = words.subspan(1);
        }
        return mask != 0 || Fail("expected a button name");
    }

    bool Number(Words& words, std::int64_t& value)
    {
        if (words.empty() || !ParseExact(words.front(), value, kDecimalBase) || value < 0 ||
            value > kMaxRouteVBlanks)
        {
            return Fail("expected a number");
        }
        words = words.subspan(1);
        return true;
    }

    static bool Keyword(Words& words, std::string_view keyword)
    {
        if (words.empty() || words.front() != keyword)
        {
            return false;
        }
        words = words.subspan(1);
        return true;
    }

    bool Event(Words& words, RouteStatement& out)
    {
        const bool image = Keyword(words, "image");
        if (!image && !Keyword(words, "display"))
        {
            return Fail("expected image or display");
        }
        if (words.empty())
        {
            return Fail("expected an event name");
        }
        script.events.push_back(
            (image ? std::string("image:") : std::string("display:")).append(words.front()));
        out.event = script.events.size();
        words = words.subspan(1);
        return true;
    }

    bool Timeout(Words& words, RouteStatement& out)
    {
        return !Keyword(words, "timeout") || Number(words, out.timeout);
    }

    bool End(Words words)
    {
        return words.empty() || Fail("unexpected \"" + std::string(words.front()) + "\"");
    }

    bool ParseWait(Words words)
    {
        RouteStatement s{.op = RouteOp::WaitEvent};
        Keyword(words, "until");
        if (Keyword(words, "vblanks"))
        {
            s.op = RouteOp::WaitVBlanks;
            return Number(words, s.amount) && End(words) && Add(s);
        }
        return Event(words, s) && Timeout(words, s) && End(words) && Add(s);
    }

    bool ParseDurationOrUntil(Words words, RouteStatement& s)
    {
        if (Keyword(words, "for"))
        {
            return Number(words, s.amount) && End(words) && Add(s);
        }
        if (!Keyword(words, "until"))
        {
            return Fail(R"(expected "for N" or "until image NAME")");
        }
        return Event(words, s) && Timeout(words, s) && End(words) && Add(s);
    }

    bool ParsePress(Words words)
    {
        RouteStatement s{.op = RouteOp::Press};
        if (!Buttons(words, s.mask))
        {
            return false;
        }
        if (words.empty())
        {
            return Add(s);
        }
        s.op = RouteOp::Every;
        if (!Keyword(words, "every") || !Number(words, s.period) || s.period < kTapVBlanks)
        {
            return Fail("expected \"every\" with a period of at least 8");
        }
        return ParseDurationOrUntil(words, s);
    }

    bool ParseRelease(Words words)
    {
        RouteStatement s{.op = RouteOp::Release};
        return Buttons(words, s.mask) && End(words) && Add(s);
    }

    bool ParseHold(Words words)
    {
        RouteStatement s{.op = RouteOp::Hold};
        return Buttons(words, s.mask) && (Keyword(words, "for") || Fail("expected \"for\"")) &&
               Number(words, s.amount) && End(words) && Add(s);
    }

    bool ParseTap(Words words)
    {
        RouteStatement s{.op = RouteOp::Hold, .amount = kTapVBlanks};
        return Buttons(words, s.mask) && End(words) && Add(s);
    }

    bool ParseWalk(Words words)
    {
        RouteStatement s{.op = RouteOp::Walk};
        return Buttons(words, s.mask) && ParseDurationOrUntil(words, s);
    }

    bool ParseStep(Words words)
    {
        std::string name;
        for (const std::string_view word : words)
        {
            if (!name.empty())
            {
                name.push_back(' ');
            }
            name.append(word);
        }
        std::erase(name, '"');
        script.steps.push_back(name);
        return !name.empty() || Fail("expected a step name");
    }

    bool ParseAt(Words words);
};

struct RouteVerb
{
    std::string_view word;
    bool (RouteParser::*parse)(Words);
};

constexpr std::array<RouteVerb, 8> kRouteVerbs = {{
    {"at", &RouteParser::ParseAt},
    {"wait", &RouteParser::ParseWait},
    {"press", &RouteParser::ParsePress},
    {"release", &RouteParser::ParseRelease},
    {"hold", &RouteParser::ParseHold},
    {"tap", &RouteParser::ParseTap},
    {"walk", &RouteParser::ParseWalk},
    {"step", &RouteParser::ParseStep},
}};

bool RouteParser::ParseAt(Words words)
{
    RouteStatement wait{.op = RouteOp::WaitAt};
    if (!Number(words, wait.amount))
    {
        return false;
    }
    if (words.size() == 1U && words.front() == "card_save")
    {
        if (!script.card_saves.empty() && wait.amount <= script.card_saves.back())
        {
            return Fail("card save times must increase");
        }
        script.card_saves.push_back(wait.amount);
        return true;
    }
    Add(wait);
    for (const RouteVerb& verb : kRouteVerbs)
    {
        if (!words.empty() && words.front() == verb.word && verb.word != "at")
        {
            return (this->*verb.parse)(words.subspan(1));
        }
    }
    return Fail("expected a statement after the time");
}

struct RouteCursor
{
    std::uint16_t held = 0;
    std::int64_t now = 0;
    std::optional<std::uint16_t> result;
};

void FailRoute(const InputScript& script, const RouteStatement& s, std::string_view what)
{
    if (!script.failed)
    {
        script.failed = true;
        core::Log::Error("input", R"(route failed at line {} (step "{}"): {})", s.line,
                         script.steps[s.step], what);
    }
}

std::uint16_t WithMask(const RouteCursor& cursor, const RouteStatement& s)
{
    return static_cast<std::uint16_t>(cursor.held | s.mask);
}

void StepHold(RouteCursor& cursor, const RouteStatement& s, std::int64_t vblank)
{
    const std::int64_t end = SaturatingAdd(cursor.now, s.amount);
    if (vblank < end)
    {
        cursor.result = WithMask(cursor, s);
        return;
    }
    cursor.now = end;
}

void StepWaitEvent(const InputScript& script, RouteCursor& cursor, const RouteStatement& s,
                   std::int64_t vblank, std::optional<std::int64_t> at)
{
    const std::int64_t limit = SaturatingAdd(cursor.now, s.timeout);
    const bool expired = s.timeout > 0 && vblank > limit;
    if (!at && !expired)
    {
        cursor.result = cursor.held;
        return;
    }
    if (!at || (s.timeout > 0 && *at > limit))
    {
        FailRoute(script, s, std::format("the event did not happen within {} VBlanks", s.timeout));
        cursor.result = cursor.held;
        return;
    }
    cursor.now = std::max(cursor.now, *at);
}

void StepEveryFor(RouteCursor& cursor, const RouteStatement& s, std::int64_t vblank)
{
    const std::int64_t taps =
        s.amount < kTapVBlanks ? 0 : ((s.amount - kTapVBlanks) / s.period) + 1;
    const std::int64_t elapsed = vblank >= cursor.now ? (vblank - cursor.now) : -1;
    const std::int64_t k = elapsed < 0 ? -1 : std::min(taps - 1, elapsed / s.period);
    if (k >= 0)
    {
        const std::int64_t offset =
            k > (std::numeric_limits<std::int64_t>::max() - kTapVBlanks) / s.period
                ? std::numeric_limits<std::int64_t>::max()
                : (k * s.period) + kTapVBlanks;
        if (vblank < SaturatingAdd(cursor.now, offset))
        {
            cursor.result = WithMask(cursor, s);
            return;
        }
    }
    cursor.now = SaturatingAdd(cursor.now, s.amount);
}

void StepEveryUntil(const InputScript& script, RouteCursor& cursor, const RouteStatement& s,
                    std::int64_t vblank, std::optional<std::int64_t> at)
{
    if (s.period <= 0 || vblank < cursor.now)
    {
        cursor.result = cursor.held;
        return;
    }
    const std::int64_t elapsed = vblank - cursor.now;
    const std::int64_t k_last = elapsed / s.period;
    const bool has_at = at.has_value() && *at <= vblank;
    const std::int64_t k_at =
        (!has_at || *at <= cursor.now) ? 0 : (((*at - cursor.now - 1) / s.period) + 1);
    const bool has_to = s.timeout > 0 && s.timeout <= elapsed;
    const std::int64_t k_to = !has_to ? 0 : (((s.timeout - 1) / s.period) + 1);
    if (has_at && k_at <= k_last && (!has_to || k_at <= k_to))
    {
        cursor.now = cursor.now + (k_at * s.period);
        return;
    }
    if (has_to && k_to <= k_last)
    {
        FailRoute(script, s, std::format("the event did not happen within {} VBlanks", s.timeout));
        cursor.result = cursor.held;
        return;
    }
    const std::int64_t last_tick = cursor.now + (k_last * s.period);
    if (vblank < SaturatingAdd(last_tick, kTapVBlanks))
    {
        cursor.result = WithMask(cursor, s);
        return;
    }
    cursor.result = cursor.held;
}

constexpr std::array<std::uint16_t, 8> kWalkCompassMasks = {
    psx::detail::kUp,    static_cast<std::uint16_t>(psx::detail::kUp | psx::detail::kRight),
    psx::detail::kRight, static_cast<std::uint16_t>(psx::detail::kDown | psx::detail::kRight),
    psx::detail::kDown,  static_cast<std::uint16_t>(psx::detail::kDown | psx::detail::kLeft),
    psx::detail::kLeft,  static_cast<std::uint16_t>(psx::detail::kUp | psx::detail::kLeft),
};
constexpr std::uint16_t kWalkDirBits = static_cast<std::uint16_t>(
    psx::detail::kUp | psx::detail::kRight | psx::detail::kDown | psx::detail::kLeft);
constexpr std::array<int, 5> kWalkProbeOffsets = {0, 1, -1, 2, -2};
constexpr std::int64_t kWalkCheckInterval = 24;
constexpr std::int64_t kWalkNudgeVBlanks = 28;
constexpr std::int32_t kWalkMinMoveFixed = 0x2000;

std::uint16_t ResolveWalkMask(const InputScript& script, const RouteStatement& s,
                              std::int64_t vblank, PartyPosFn party_pos)
{
    const auto base_dir = static_cast<std::uint16_t>(s.mask & kWalkDirBits);
    const auto extra = static_cast<std::uint16_t>(s.mask & ~kWalkDirBits);
    const std::span compass(kWalkCompassMasks);
    const auto it = std::ranges::find(compass, base_dir);
    if (it == compass.end() || party_pos == nullptr)
    {
        return s.mask;
    }
    const int base_idx = static_cast<int>(it - compass.begin());
    WalkNavState& nav = script.walk;
    std::int32_t x = 0;
    std::int32_t y = 0;
    if (party_pos(x, y))
    {
        if (nav.active_line != s.line || nav.last_check_vblank < 0 ||
            vblank < nav.last_check_vblank)
        {
            nav = WalkNavState{.active_line = s.line,
                               .last_check_vblank = vblank,
                               .nudge_until_vblank = -1,
                               .last_x = x,
                               .last_y = y,
                               .probe_index = 0};
        }
        else if (vblank - nav.last_check_vblank >= kWalkCheckInterval)
        {
            const std::int64_t dx =
                std::abs(static_cast<std::int64_t>(x) - static_cast<std::int64_t>(nav.last_x));
            const std::int64_t dy =
                std::abs(static_cast<std::int64_t>(y) - static_cast<std::int64_t>(nav.last_y));
            if (dx + dy < kWalkMinMoveFixed)
            {
                const int probe_count = static_cast<int>(kWalkProbeOffsets.size()) - 1;
                nav.probe_index = (nav.probe_index % probe_count) + 1;
                nav.nudge_until_vblank = vblank + kWalkNudgeVBlanks;
            }
            else if (nav.probe_index != 0 && vblank >= nav.nudge_until_vblank)
            {
                nav.probe_index = 0;
            }
            nav.last_x = x;
            nav.last_y = y;
            nav.last_check_vblank = vblank;
        }
    }
    const int dir_count = static_cast<int>(kWalkCompassMasks.size());
    const int offset = kWalkProbeOffsets[static_cast<std::size_t>(nav.probe_index)];
    const int idx = core::math::PosMod(base_idx + offset, dir_count);
    return static_cast<std::uint16_t>(kWalkCompassMasks[static_cast<std::size_t>(idx)] | extra);
}

void StepWalk(const InputScript& script, RouteCursor& cursor, const RouteStatement& s,
              std::int64_t vblank, std::optional<std::int64_t> at, PartyPosFn party_pos)
{
    if (s.event == 0)
    {
        const std::int64_t end = SaturatingAdd(cursor.now, s.amount);
        if (vblank < end)
        {
            cursor.result = static_cast<std::uint16_t>(
                cursor.held | ResolveWalkMask(script, s, vblank, party_pos));
            return;
        }
        cursor.now = end;
        return;
    }
    if (at && *at <= vblank)
    {
        cursor.now = std::max(cursor.now, *at);
        return;
    }
    if (s.timeout > 0 && vblank - cursor.now >= s.timeout)
    {
        FailRoute(script, s, std::format("the event did not happen within {} VBlanks", s.timeout));
        cursor.result = cursor.held;
        return;
    }
    cursor.result =
        static_cast<std::uint16_t>(cursor.held | ResolveWalkMask(script, s, vblank, party_pos));
}

void Step(const InputScript& script, RouteCursor& cursor, const RouteStatement& s,
          std::int64_t vblank, EventVBlankFn event_vblank, const void* event_user,
          PartyPosFn party_pos)
{
    std::optional<std::int64_t> at;
    if (s.event != 0 && event_vblank != nullptr)
    {
        at = event_vblank(script.events[s.event - 1], event_user);
    }
    switch (s.op)
    {
    case RouteOp::Press:
        cursor.held = static_cast<std::uint16_t>(cursor.held | s.mask);
        break;
    case RouteOp::Release:
        cursor.held = static_cast<std::uint16_t>(cursor.held & ~s.mask);
        break;
    case RouteOp::Hold:
        StepHold(cursor, s, vblank);
        break;
    case RouteOp::WaitVBlanks:
        cursor.now = SaturatingAdd(cursor.now, s.amount);
        break;
    case RouteOp::WaitAt:
        cursor.now = s.amount;
        break;
    case RouteOp::WaitEvent:
        StepWaitEvent(script, cursor, s, vblank, at);
        break;
    case RouteOp::Every:
        if (s.event == 0)
        {
            StepEveryFor(cursor, s, vblank);
        }
        else
        {
            StepEveryUntil(script, cursor, s, vblank, at);
        }
        break;
    case RouteOp::Walk:
        StepWalk(script, cursor, s, vblank, at, party_pos);
        break;
    }
}

}

// Recordings consist of ordered, non-overlapping absolute holds. Other routes
// retain the interpreter, including event waits and relative movement.
static std::vector<RoutePress> IndexRecording(std::span<const RouteStatement> statements)
{
    std::vector<RoutePress> spans;
    while (statements.size() >= 2U)
    {
        const auto& at = statements[0];
        const auto& hold = statements[1];
        if (at.op != RouteOp::WaitAt || hold.op != RouteOp::Hold ||
            (!spans.empty() && at.amount < spans.back().until) ||
            hold.amount > std::numeric_limits<std::int64_t>::max() - at.amount)
        {
            return {};
        }
        spans.push_back({hold.mask, at.amount, at.amount + hold.amount});
        statements = statements.subspan(2U);
    }
    if (!statements.empty())
    {
        return {};
    }
    return spans;
}

bool ParseInputScript(std::string_view text, InputScript& out, std::string& error)
{
    out = InputScript{};
    RouteParser parser{.script = out, .line = 0, .error = {}};
    std::vector<std::string_view> words;
    std::size_t line_start = 0U;
    while (line_start <= text.size())
    {
        const std::size_t nl = text.find('\n', line_start);
        std::string_view raw = nl == std::string_view::npos
                                   ? text.substr(line_start)
                                   : text.substr(line_start, nl - line_start);
        const bool done = nl == std::string_view::npos;
        line_start = done ? text.size() + 1U : nl + 1U;
        if (done && raw.empty())
        {
            break;
        }
        ++parser.line;
        constexpr std::string_view kRules = "# bof3-replay-v1 ";
        if (raw.starts_with(kRules))
        {
            out.replay_rules = raw.substr(kRules.size());
            std::erase(out.replay_rules, '\r');
        }
        const std::size_t hash = raw.find('#');
        if (hash != std::string_view::npos)
        {
            raw = raw.substr(0U, hash);
        }
        words.clear();
        std::size_t pos = 0U;
        while (pos < raw.size())
        {
            while (pos < raw.size() && core::string::IsAsciiSpace(raw[pos]))
            {
                ++pos;
            }
            const std::size_t start = pos;
            while (pos < raw.size() && !core::string::IsAsciiSpace(raw[pos]))
            {
                ++pos;
            }
            if (pos > start)
            {
                words.push_back(raw.substr(start, pos - start));
            }
        }
        if (words.empty())
        {
            continue;
        }
        const std::span verbs(kRouteVerbs);
        const auto verb = std::ranges::find(verbs, words.front(), &RouteVerb::word);
        const bool ok =
            verb != verbs.end()
                ? (parser.*verb->parse)(std::span<const std::string_view>(words).subspan(1))
                : parser.Fail("unknown statement \"" + std::string(words.front()) + "\"");
        if (!ok)
        {
            error = "line " + std::to_string(parser.line) + ": " + parser.error;
            return false;
        }
    }
    out.recording = IndexRecording(out.statements);
    return true;
}

std::uint16_t SampleInputScript(const InputScript& script, std::int64_t vblank,
                                EventVBlankFn event_vblank, const void* event_user,
                                PartyPosFn party_pos)
{
    if (!script.recording.empty())
    {
        const auto it = std::ranges::upper_bound(script.recording, vblank, {}, &RoutePress::until);
        return it != script.recording.end() && it->from <= vblank ? it->mask : 0U;
    }
    RouteCursor cursor;
    for (const RouteStatement& s : script.statements)
    {
        if (cursor.now > vblank)
        {
            break;
        }
        Step(script, cursor, s, vblank, event_vblank, event_user, party_pos);
        if (cursor.result)
        {
            return *cursor.result;
        }
    }
    return cursor.held;
}

namespace
{
std::optional<bool> ParseReplayBool(std::string_view value) noexcept
{
    if (value == "true" || value == "1")
    {
        return true;
    }
    if (value == "false" || value == "0")
    {
        return false;
    }
    return std::nullopt;
}

std::optional<int> ParseReplayRngMode(std::string_view value) noexcept
{
    const std::string lower = core::string::LowerAscii(value);
    if (lower == "original")
    {
        return static_cast<int>(runtime::RngMode::Original);
    }
    if (lower == "modern")
    {
        return static_cast<int>(runtime::RngMode::Modern);
    }
    if (lower == "lucky")
    {
        return static_cast<int>(runtime::RngMode::Lucky);
    }
    if (lower == "raw_modern")
    {
        return static_cast<int>(runtime::RngMode::RawModern);
    }
    return std::nullopt;
}

void ParseReplayModIds(std::string_view token, std::vector<std::string>& out)
{
    out.clear();
    const std::size_t hash = token.find('#');
    std::string_view list = hash == std::string_view::npos ? token : token.substr(0U, hash);
    while (!list.empty())
    {
        const std::size_t comma = list.find(',');
        const std::string_view item =
            comma == std::string_view::npos ? list : list.substr(0U, comma);
        list = comma == std::string_view::npos ? std::string_view{} : list.substr(comma + 1U);
        const std::size_t at = item.find('@');
        const std::string_view id = at == std::string_view::npos ? item : item.substr(0U, at);
        if (!id.empty())
        {
            out.emplace_back(id);
        }
    }
}

constexpr std::size_t kSettingBoolCount = 3U;
constexpr std::array<std::pair<std::string_view, bool Settings::*>, kSettingBoolCount>
    kReplaySettingBools{{
        {"skip_logo", &Settings::skip_logo},
        {"rollback", &Settings::fix_item_rollback},
        {"desert", &Settings::fix_desert_notes},
    }};

constexpr std::size_t kCheatBoolCount = 11U;
constexpr std::array<std::pair<std::string_view, bool CheatSettings::*>, kCheatBoolCount>
    kReplayCheatBools{{
        {"no_encounters", &CheatSettings::no_random_encounters},
        {"fast_run", &CheatSettings::fast_run},
        {"second_wind", &CheatSettings::second_wind},
        {"shared_training", &CheatSettings::shared_training},
        {"keep_fishing_lure", &CheatSettings::keep_fishing_lure},
        {"master_learn_all", &CheatSettings::master_learn_all},
        {"always_run", &CheatSettings::always_run},
        {"always_sort", &CheatSettings::always_sort},
        {"uncapped_damage", &CheatSettings::uncapped_damage},
        {"desert_compass", &CheatSettings::desert_compass},
    }};

void ApplyReplayBoolField(std::string_view key, bool val, Options& options, Settings& settings)
{
    if (key == "vanilla")
    {
        options.vanilla = val;
        if (val)
        {
            ApplyVanillaSettings(settings);
        }
        return;
    }
    if (key == "fast_cd")
    {
        options.fast_cd_load = val;
        settings.fast_cd_load = val;
        return;
    }
    for (const auto& [name, field] : kReplaySettingBools)
    {
        if (key == name)
        {
            settings.*field = val;
            return;
        }
    }
    for (const auto& [name, field] : kReplayCheatBools)
    {
        if (key == name)
        {
            settings.cheats.*field = val;
            return;
        }
    }
}

constexpr std::array<std::pair<std::string_view, int CheatSettings::*>, 43> kReplayCheatInts{{
    {"fast_run_speed", &CheatSettings::fast_run_speed},
    {"leveling", &CheatSettings::leveling_speed},
    {"zenny", &CheatSettings::zenny_multiplier},
    {"drops", &CheatSettings::drop_rate_multiplier},
    {"items", &CheatSettings::item_multiplier},
    {"encounter_rate", &CheatSettings::encounter_rate},
    {"bench_exp", &CheatSettings::bench_exp_percent},
    {"learn", &CheatSettings::learn_rate_mode},
    {"learn_pct", &CheatSettings::learn_rate_percent},
    {"steal", &CheatSettings::steal_rate_mode},
    {"steal_pct", &CheatSettings::steal_rate_percent},
    {"escape", &CheatSettings::escape_rate_mode},
    {"escape_pct", &CheatSettings::escape_rate_percent},
    {"scaling_curve", &CheatSettings::scaling_curve},
    {"enemy_pack_scaling", &CheatSettings::enemy_pack_scaling},
    {"boss_scaling_mode", &CheatSettings::boss_scaling_mode},
    {"max_level", &CheatSettings::max_level},
    {"master_penalty", &CheatSettings::master_penalty_mode},
    {"master_level", &CheatSettings::master_level_mode},
    {"recovery", &CheatSettings::post_battle_recovery},
    {"magic_int_scaling", &CheatSettings::magic_int_scaling},
    {"spell_crit_percent", &CheatSettings::spell_crit_percent},
    {"difficulty_scaling_mode", &CheatSettings::difficulty_scaling_mode},
    {"monster_level_offset", &CheatSettings::monster_level_offset},
    {"monster_level_target", &CheatSettings::monster_level_target},
    {"dragon_trial", &CheatSettings::world_tier},
    {"dragon_trial_director", &CheatSettings::dragon_trial_director},
    {"enemy_action_tickets", &CheatSettings::enemy_action_tickets},
    {"enemy_ticket_attackers", &CheatSettings::enemy_ticket_attackers},
    {"enemy_ticket_aoe", &CheatSettings::enemy_ticket_aoe},
    {"enemy_ticket_support", &CheatSettings::enemy_ticket_support},
    {"enemy_ticket_defend", &CheatSettings::enemy_ticket_defend},
    {"step_regen", &CheatSettings::field_step_regen},
    {"step_regen_percent", &CheatSettings::field_step_regen_percent},
    {"ap_cost", &CheatSettings::ap_cost_percent},
    {"dragon_ap", &CheatSettings::dragon_ap_percent},
    {"shop_buy", &CheatSettings::shop_buy_percent},
    {"shop_sell", &CheatSettings::shop_sell_percent},
    {"fairy", &CheatSettings::fairy_speed},
    {"fishing", &CheatSettings::fishing_tension_mode},
    {"desert_water", &CheatSettings::desert_water_mode},
    {"party_change_anywhere", &CheatSettings::party_change_anywhere},
    {"level_lock", &CheatSettings::level_lock},
}};

void ApplyReplayIntField(std::string_view key, int val, Settings& settings)
{
    if (key == "text")
    {
        settings.message_speed = val;
        return;
    }
    for (const auto& [name, field] : kReplayCheatInts)
    {
        if (key == name)
        {
            settings.cheats.*field = val;
            return;
        }
    }
}

void RecordReplayHeaderField(std::string_view key, const std::string& val, ReplayHeader& out)
{
    if (key == "vanilla")
    {
        out.vanilla = ParseReplayBool(val);
    }
    else if (key == "fast_cd")
    {
        out.fast_cd = ParseReplayBool(val);
    }
    else if (key == "skip_logo")
    {
        out.skip_logo = ParseReplayBool(val);
    }
    else if (key == "seed")
    {
        std::uint32_t seed = 0U;
        if (ParseExact(val, seed, kDecimalBase))
        {
            out.seed = seed;
        }
    }
    else if (key == "rng")
    {
        out.rng_mode = ParseReplayRngMode(val);
    }
    else if (key == "assets")
    {
        out.assets = val;
    }
    else if (key == "mods")
    {
        out.mods_token = val;
        ParseReplayModIds(val, out.mod_ids);
    }
}

void ApplyReplayMonsterScaling(std::string_view val, Settings& settings)
{
    const SettingSpec* spec = FindSetting("cheats.monster_level_scaling");
    if (spec == nullptr)
    {
        return;
    }
    for (const ChoiceOption& choice : spec->choices)
    {
        if (choice.config_name == val)
        {
            settings.cheats.monster_level_scaling = choice.value;
            return;
        }
    }
}

void ApplyReplayHeaderEntry(std::string_view key, std::string_view val, Options& options,
                            Settings& settings)
{
    if (key == "seed" || key == "rng" || key == "assets" || key == "mods")
    {
        return;
    }
    if (key == "monster_scaling")
    {
        ApplyReplayMonsterScaling(val, settings);
        return;
    }
    if (const auto b = ParseReplayBool(val))
    {
        ApplyReplayBoolField(key, *b, options, settings);
    }
    int num = 0;
    if (ParseExact(val, num, kDecimalBase))
    {
        ApplyReplayIntField(key, num, settings);
    }
}
} // namespace

bool ParseReplayHeader(std::string_view rules_line, ReplayHeader& out)
{
    out = {};
    constexpr std::string_view kPrefix = "# bof3-replay-v1 ";
    if (rules_line.starts_with(kPrefix))
    {
        rules_line.remove_prefix(kPrefix.size());
    }
    while (!rules_line.empty() && (rules_line.back() == '\r' || rules_line.back() == '\n'))
    {
        rules_line.remove_suffix(1U);
    }
    out.raw = std::string(rules_line);
    std::size_t pos = 0U;
    while (pos < out.raw.size())
    {
        while (pos < out.raw.size() && core::string::IsAsciiSpace(out.raw[pos]))
        {
            ++pos;
        }
        const std::size_t start = pos;
        while (pos < out.raw.size() && !core::string::IsAsciiSpace(out.raw[pos]))
        {
            ++pos;
        }
        if (pos == start)
        {
            break;
        }
        const std::string_view token(out.raw.data() + start, pos - start);
        const std::size_t eq = token.find('=');
        if (eq == std::string_view::npos || eq == 0U)
        {
            continue;
        }
        const std::string key(token.substr(0U, eq));
        const std::string val(token.substr(eq + 1U));
        out.entries.emplace_back(key, val);
        RecordReplayHeaderField(key, val, out);
    }
    return !out.entries.empty();
}

void ApplyReplayHeader(const ReplayHeader& header, Options& options, Settings& settings)
{
    if (header.vanilla.has_value())
    {
        settings.cheats = CheatSettings{};
        options.vanilla = *header.vanilla;
        if (*header.vanilla)
        {
            ApplyVanillaSettings(settings);
        }
    }
    for (const auto& [key, val] : header.entries)
    {
        ApplyReplayHeaderEntry(key, val, options, settings);
    }
    if (header.seed)
    {
        options.victory_seed = *header.seed;
    }
    const int min_rng = static_cast<int>(runtime::RngMode::Original);
    const int max_rng = static_cast<int>(runtime::RngMode::RawModern);
    if (header.rng_mode && *header.rng_mode >= min_rng && *header.rng_mode <= max_rng)
    {
        settings.rng_mode = static_cast<runtime::RngMode>(*header.rng_mode);
    }
    if (!header.mod_ids.empty() && options.mod_ids.empty())
    {
        options.mod_ids = header.mod_ids;
    }
}

}
