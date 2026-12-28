#include "engine/ui/screens/pocket_guide.h"

#include "engine/core/fs/fs.h"
#include "engine/core/math/math.h"
#include "engine/core/text/strings.h"
#include "engine/core/text/utf8.h"
#include "engine/core/toml/toml.h"
#include "engine/input/keybindings.h"
#include "engine/ui/screens/menu.h"
#include "engine/ui/toolkit/canvas.h"
#include "engine/ui/toolkit/components.h"
#include "engine/ui/toolkit/draw_backend.h"
#include "engine/ui/toolkit/markdown.h"
#include "engine/ui/toolkit/nav_input.h"
#include "engine/ui/toolkit/prompts.h"
#include "engine/ui/toolkit/theme.h"
#include "engine/ui/toolkit/widgets.h"
#include "sdk/runtime/ui_skin.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace ui
{
using namespace runtime;

namespace
{

constexpr std::size_t kMaxGuideFileBytes = 8UZ * 1024UZ * 1024UZ;
constexpr std::size_t kMinWrapCols = 24U;
constexpr std::size_t kTabSpaces = 4U;
constexpr int kWheelLines = 3;
constexpr int kPageStepMin = 6;
constexpr float kScrimAlpha = 0.62F;
constexpr float kPanelAlpha = 0.96F;
constexpr float kMarginPx = 14.0F;
constexpr float kPadPx = 12.0F;
constexpr float kRadiusFrac = 0.4F;
constexpr float kHalf = 0.5F;
constexpr float kDouble = 2.0F;
constexpr float kFontPx = 14.5F;
constexpr float kMonoFontPx = 13.0F;
constexpr float kLineStepFrac = 1.42F;
constexpr float kIndexCardEm = 3.45F;
constexpr float kIndexCardGapPx = 4.0F;
constexpr float kIndexStripeWidthPx = 4.0F;
constexpr float kSummaryBannerEm = 4.1F;
constexpr float kPillFontScale = 0.72F;
constexpr float kPillPadXPx = 7.0F;
constexpr float kPillHeightEm = 1.35F;
constexpr float kPillRadiusPx = 4.0F;
constexpr float kPillBgAlpha = 0.22F;
constexpr float kBannerBgAlpha = 0.14F;
constexpr float kPercentScale = 100.0F;
constexpr float kScrollbarWidthPx = 8.0F;
constexpr float kMonoAdvanceRatio = 0.58F;
constexpr unsigned char kAsciiPrintableMin = 0x20U;
constexpr std::size_t kWrapThirdDivisor = 3U;
constexpr float kSidebarInsetPx = 4.0F;
constexpr float kSidebarActiveAlpha = 0.9F;
constexpr float kSidebarFocusBorderPx = 1.5F;
constexpr float kSidebarRadiusScale = 0.35F;
constexpr float kMatchPadPx = 4.0F;
constexpr float kMatchRadiusPx = 3.0F;
constexpr float kMatchActiveAlpha = 0.28F;
constexpr float kMatchPassiveAlpha = 0.14F;
constexpr float kScrollbarTrackAlpha = 0.35F;
constexpr float kScrollbarThumbAlpha = 0.85F;
constexpr float kScrollbarRadiusPx = 4.0F;
constexpr float kFooterHintFontScale = 0.88F;
constexpr std::size_t kMinRuleChars = 3U;
constexpr float kRuleThicknessPx = 1.5F;
constexpr float kRuleAlpha = 0.35F;
constexpr float kTableRuleThicknessPx = 1.0F;
constexpr float kTableRuleAlpha = 0.55F;
constexpr float kRuleOffsetFrac = 0.45F;
constexpr float kTableRuleOffsetFrac = 0.42F;
constexpr float kHeadingFillAlpha = 0.12F;
constexpr float kHeadingFillRadiusPx = 2.0F;

constexpr Color4 kCategoryDragonViolet{0.68F, 0.50F, 0.94F, 1.0F};
constexpr Color4 kCategoryCombatCrimson{0.90F, 0.42F, 0.40F, 1.0F};
constexpr Color4 kCategorySideTeal{0.28F, 0.78F, 0.78F, 1.0F};
constexpr Color4 kCategoryEnhancedCyan{0.34F, 0.72F, 0.95F, 1.0F};

#include "engine/ui/screens/pocket_guide_codex.inc"

constexpr std::array<HintSpec, 4> kGuideIndexHints = {{
    {"Open", {NavKey::Confirm, NavKey::Count}},
    {"Move", {NavKey::Up, NavKey::Down}},
    {"Tabs", {NavKey::TabPrev, NavKey::TabNext}},
    {"Close", {NavKey::Back, NavKey::Count}},
}};

constexpr std::array<HintSpec, 5> kGuideHints = {{
    {"Scroll", {NavKey::Up, NavKey::Down}},
    {"Page", {NavKey::Confirm, NavKey::Count}},
    {"Search", {NavKey::Search, NavKey::Count}},
    {"Back", {NavKey::Back, NavKey::Count}},
    {"Top/End", {NavKey::First, NavKey::Last}},
}};

constexpr std::array<HintSpec, 3> kGuideSearchHints = {{
    {"Next Match", {NavKey::Confirm, NavKey::Count}},
    {"Prev/Next", {NavKey::Up, NavKey::Down}},
    {"Done", {NavKey::Back, NavKey::Count}},
}};

void EmitSfx(runtime::SkinSfxID* sfx_out, runtime::SkinSfxID id) noexcept
{
    if (sfx_out != nullptr)
    {
        *sfx_out = id;
    }
}

bool HasNav(NavMask fired, NavKey k) noexcept
{
    return (fired & Bit(k)) != 0U;
}

int NavDelta(NavMask fired, NavKey neg, NavKey pos) noexcept
{
    return (HasNav(fired, pos) ? 1 : 0) - (HasNav(fired, neg) ? 1 : 0);
}

bool IsMarkdownExtension(const std::filesystem::path& p)
{
    return core::string::LowerAscii(p.extension().string()) == ".md";
}

bool IsGuideExtension(const std::filesystem::path& p)
{
    const std::string ext = core::string::LowerAscii(p.extension().string());
    return ext == ".txt" || ext == ".md";
}

std::string NormalizeRawLine(std::string_view line)
{
    std::string out;
    out.reserve(line.size());
    for (const char ch : line)
    {
        if (ch == '\r')
        {
            continue;
        }
        if (ch == '\t')
        {
            const std::size_t pad = kTabSpaces - (out.size() % kTabSpaces);
            out.append(pad, ' ');
        }
        else if (static_cast<unsigned char>(ch) >= kAsciiPrintableMin)
        {
            out.push_back(ch);
        }
    }
    return out;
}

std::vector<std::string> SplitTextToLines(std::string_view text)
{
    std::vector<std::string> lines;
    std::size_t pos = 0U;
    while (pos <= text.size())
    {
        const std::size_t nl = text.find('\n', pos);
        const std::size_t end = nl == std::string_view::npos ? text.size() : nl;
        lines.push_back(NormalizeRawLine(text.substr(pos, end - pos)));
        if (nl == std::string_view::npos)
        {
            break;
        }
        pos = nl + 1U;
    }
    if (lines.empty())
    {
        lines.emplace_back();
    }
    return lines;
}

std::string LowerCaseCopy(std::string_view s)
{
    return core::string::LowerAscii(s);
}

bool LineMatchesQuery(std::string_view line, std::string_view lower_query)
{
    if (lower_query.empty())
    {
        return false;
    }
    return LowerCaseCopy(line).contains(lower_query);
}

std::string ActiveDocKey(const PocketGuideState& st)
{
    if (st.tab == PocketGuideTab::Codex)
    {
        const int idx =
            core::math::Clamp(st.codex_section, 0, static_cast<int>(kCodexSections.size()) - 1);
        return std::string("codex:") +
               std::string(kCodexSections[static_cast<std::size_t>(idx)].id);
    }
    if (st.files.empty())
    {
        return "local:<empty>";
    }
    const int idx = core::math::Clamp(st.file_index, 0, static_cast<int>(st.files.size()) - 1);
    return std::string("file:") + st.files[static_cast<std::size_t>(idx)].path.string();
}

void LoadEmptyLocalGuideHelp(PocketGuideState& st)
{
    st.raw_lines = {
        "No local guides found.",
        "",
        "Place .txt or .md walkthroughs/guides inside a 'guides/' folder",
        "next to the executable, your working directory, or your data folder.",
        "",
        "Searched folders:",
    };
    for (const auto& dir : st.search_dirs)
    {
        st.raw_lines.push_back("  - " + dir.string());
    }
}

void ResetGuideBuffers(PocketGuideState& st, std::string key)
{
    st.loaded_key = std::move(key);
    st.raw_lines.clear();
    st.wrapped_lines.clear();
    st.wrapped_cols = 0U;
    st.raw_markdown.clear();
    st.use_markdown = false;
    st.md_cache.Clear();
}

void LoadActiveRawLines(PocketGuideState& st)
{
    std::string key = ActiveDocKey(st);
    if (st.loaded_key == key && !st.raw_lines.empty())
    {
        return;
    }
    ResetGuideBuffers(st, std::move(key));
    if (st.tab == PocketGuideTab::Codex)
    {
        const int idx =
            core::math::Clamp(st.codex_section, 0, static_cast<int>(kCodexSections.size()) - 1);
        const auto& sec = kCodexSections[static_cast<std::size_t>(idx)];
        st.raw_lines.reserve(sec.lines.size());
        for (const std::string_view line : sec.lines)
        {
            st.raw_lines.emplace_back(line);
            st.raw_markdown.append(line);
            st.raw_markdown.push_back('\n');
        }
        st.use_markdown = true;
        return;
    }
    if (st.files.empty())
    {
        LoadEmptyLocalGuideHelp(st);
        return;
    }
    const int idx = core::math::Clamp(st.file_index, 0, static_cast<int>(st.files.size()) - 1);
    const auto& entry = st.files[static_cast<std::size_t>(idx)];
    const auto bytes = core::fs::ReadFileBytes(entry.path);
    if (!bytes)
    {
        st.raw_lines = {"Could not read guide file:", entry.path.string()};
        return;
    }
    if (bytes->size() > kMaxGuideFileBytes)
    {
        st.raw_lines = {"Guide file exceeds 8 MiB safety limit:", entry.path.string()};
        return;
    }
    const std::string_view text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    st.raw_lines = SplitTextToLines(text);
    if (IsMarkdownExtension(entry.path))
    {
        st.raw_markdown.assign(text);
        st.use_markdown = true;
    }
}

void RebuildMatchesInternal(PocketGuideState& st, bool jump_to_first)
{
    st.search_matches.clear();
    st.search_cursor = -1;
    if (st.search_query.empty())
    {
        return;
    }
    if (st.use_markdown && !st.md_cache.Layout().lines.empty())
    {
        st.search_matches = ::ui::FindMarkdownMatches(st.md_cache.Layout(), st.search_query);
    }
    else
    {
        const std::string lower = LowerCaseCopy(st.search_query);
        for (std::size_t i = 0U; i < st.wrapped_lines.size(); ++i)
        {
            if (LineMatchesQuery(st.wrapped_lines[i].text, lower))
            {
                st.search_matches.push_back(static_cast<int>(i));
            }
        }
    }
    if (!st.search_matches.empty())
    {
        st.search_cursor = 0;
        if (jump_to_first)
        {
            st.SetCurrentScroll(std::max(0, st.search_matches.front() - 2));
        }
    }
}

void SetFileScroll(std::vector<std::pair<std::string, int>>& entries, std::string_view name,
                   int line)
{
    const int clamped = std::max(0, line);
    for (auto& [k, v] : entries)
    {
        if (k == name)
        {
            v = clamped;
            return;
        }
    }
    entries.emplace_back(std::string(name), clamped);
}

int FindFileScroll(const std::vector<std::pair<std::string, int>>& entries,
                   std::string_view name) noexcept
{
    for (const auto& [k, v] : entries)
    {
        if (k == name)
        {
            return std::max(0, v);
        }
    }
    return 0;
}

void RecordBookmarkState(PocketGuideState& st)
{
    st.bookmarks.last_tab = static_cast<int>(st.tab);
    st.bookmarks.last_codex_section = st.codex_section;
    if (!st.files.empty())
    {
        const int idx = core::math::Clamp(st.file_index, 0, static_cast<int>(st.files.size()) - 1);
        const std::string& name = st.files[static_cast<std::size_t>(idx)].name;
        st.bookmarks.last_file = name;
        SetFileScroll(st.bookmarks.file_scroll, name, st.file_scroll);
    }
    st.bookmarks_dirty = true;
}

int SidebarCount(const PocketGuideState& st) noexcept
{
    return st.tab == PocketGuideTab::Codex ? static_cast<int>(kCodexSections.size())
                                           : static_cast<int>(st.files.size());
}

int SidebarSelectedIndex(const PocketGuideState& st) noexcept
{
    return st.tab == PocketGuideTab::Codex ? st.codex_section : st.file_index;
}

void TryAddGuideEntry(const std::filesystem::directory_entry& entry,
                      std::set<std::filesystem::path>& seen, std::vector<LocalGuideEntry>& out)
{
    std::error_code file_ec;
    if (!entry.is_regular_file(file_ec) || file_ec || !IsGuideExtension(entry.path()))
    {
        return;
    }
    const auto norm = std::filesystem::weakly_canonical(entry.path(), file_ec);
    const auto key = file_ec ? entry.path().lexically_normal() : norm;
    const auto size = entry.file_size(file_ec);
    if (!file_ec && size <= kMaxGuideFileBytes && seen.insert(key).second)
    {
        out.push_back(LocalGuideEntry{
            .name = entry.path().filename().string(),
            .path = entry.path(),
            .byte_size = static_cast<std::size_t>(size),
        });
    }
}

void ScanGuideDirectory(const std::filesystem::path& dir, std::set<std::filesystem::path>& seen,
                        std::vector<LocalGuideEntry>& out)
{
    std::error_code ec;
    if (dir.empty() || !core::fs::IsDirectory(dir))
    {
        return;
    }
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec))
    {
        if (ec)
        {
            break;
        }
        TryAddGuideEntry(entry, seen, out);
    }
}

std::size_t LeadingSpaces(std::string_view text) noexcept
{
    std::size_t count = 0U;
    while (count < text.size() && text[count] == ' ')
    {
        ++count;
    }
    return count;
}

std::string_view TrimSpaces(std::string_view text)
{
    while (!text.empty() && text.front() == ' ')
    {
        text.remove_prefix(1U);
    }
    while (!text.empty() && text.back() == ' ')
    {
        text.remove_suffix(1U);
    }
    return text;
}

bool IsRepeatedRule(std::string_view text) noexcept
{
    text = TrimSpaces(text);
    if (text.size() < kMinRuleChars)
    {
        return false;
    }
    return std::ranges::all_of(text, [c = text.front()](char ch) { return ch == c; }) &&
           (text.front() == '-' || text.front() == '=' || text.front() == '_');
}

bool IsTableRule(std::string_view text) noexcept
{
    if (text.find('-') == std::string_view::npos ||
        !std::ranges::all_of(
            text,
            [](char ch) { return ch == ' ' || ch == '-' || ch == '|' || ch == '+' || ch == ':'; }))
    {
        return false;
    }
    std::size_t groups = 0U;
    bool in_group = false;
    for (const char ch : text)
    {
        if (ch == '-')
        {
            if (!in_group)
            {
                ++groups;
                in_group = true;
            }
        }
        else if (ch != '|')
        {
            in_group = false;
        }
    }
    return groups >= 2U;
}

struct RawGuideLine
{
    std::string text;
    GuideLineKind kind = GuideLineKind::Body;
};

RawGuideLine ParseRawGuideLine(std::string_view normalized, bool next_is_table_rule)
{
    const std::string_view trimmed = TrimSpaces(normalized);
    if (trimmed.empty())
    {
        return {};
    }
    if (trimmed.starts_with("## ") || trimmed.starts_with("### "))
    {
        const std::size_t prefix = trimmed.starts_with("## ") ? 3U : 4U;
        return {std::string(TrimSpaces(trimmed.substr(prefix))), GuideLineKind::Subheading};
    }
    if (trimmed.starts_with("# "))
    {
        return {std::string(TrimSpaces(trimmed.substr(2U))), GuideLineKind::Heading};
    }
    if (IsRepeatedRule(trimmed))
    {
        return {"", GuideLineKind::Rule};
    }
    if (IsTableRule(normalized))
    {
        return {"", GuideLineKind::TableRule};
    }
    if (trimmed.starts_with("- ") || trimmed.starts_with("* "))
    {
        const std::size_t indent = LeadingSpaces(normalized);
        return {std::string(indent, ' ') + "- " + std::string(TrimSpaces(trimmed.substr(2U))),
                GuideLineKind::Bullet};
    }
    if (next_is_table_rule)
    {
        return {std::string(normalized), GuideLineKind::TableHeader};
    }
    return {std::string(normalized), GuideLineKind::Body};
}

std::size_t MeasureWrapIndent(const std::string& normalized, std::size_t cols) noexcept
{
    std::size_t indent = 0U;
    const std::size_t limit = cols / kWrapThirdDivisor;
    while (indent < normalized.size() && indent < limit && normalized[indent] == ' ')
    {
        ++indent;
    }
    return indent;
}

std::size_t FindWrapCut(std::string_view normalized, std::size_t pos, std::size_t avail) noexcept
{
    const std::size_t cut = pos + avail;
    const std::size_t space = normalized.rfind(' ', cut);
    if (space != std::string::npos && space > pos + (avail / kWrapThirdDivisor))
    {
        return space;
    }
    return cut;
}

std::size_t SkipSpaces(std::string_view text, std::size_t pos) noexcept
{
    while (pos < text.size() && text[pos] == ' ')
    {
        ++pos;
    }
    return pos;
}

WrappedGuideLine MakeWrappedChunk(std::size_t idx, std::string_view line, std::size_t pos,
                                  std::size_t prefix, std::size_t cut, GuideLineKind kind)
{
    std::string chunk(prefix, ' ');
    chunk.append(line.data() + pos, cut - pos);
    return {idx, std::move(chunk), kind};
}

std::size_t NextWrapCut(std::string_view line, std::size_t pos, std::size_t available) noexcept
{
    if (line.size() - pos <= available)
    {
        return line.size();
    }
    return FindWrapCut(line, pos, available);
}

void WrapSingleLine(std::size_t idx, const RawGuideLine& raw, std::size_t cols,
                    std::vector<WrappedGuideLine>& out)
{
    if (raw.kind == GuideLineKind::TableRule || raw.kind == GuideLineKind::Rule ||
        raw.text.empty() || raw.text.size() <= cols)
    {
        out.push_back(raw.kind == GuideLineKind::TableRule || raw.kind == GuideLineKind::Rule ||
                              raw.text.empty()
                          ? WrappedGuideLine{idx, {}, raw.kind}
                          : WrappedGuideLine{idx, raw.text, raw.kind});
        return;
    }
    const std::string& line = raw.text;
    const std::size_t indent = raw.kind == GuideLineKind::Bullet ? LeadingSpaces(line) + 2U
                                                                 : MeasureWrapIndent(line, cols);
    const std::size_t first_cut = FindWrapCut(line, 0U, cols);
    out.push_back(MakeWrappedChunk(idx, line, 0U, 0U, first_cut, raw.kind));
    std::size_t pos = first_cut;
    while (true)
    {
        pos = SkipSpaces(line, pos);
        if (pos >= line.size())
        {
            return;
        }
        const std::size_t available = indent < cols ? cols - indent : cols;
        const std::size_t cut = NextWrapCut(line, pos, available);
        out.push_back(MakeWrappedChunk(idx, line, pos, indent, cut, raw.kind));
        pos = cut;
    }
}
} // namespace

std::span<const CodexSection> BuiltInCodexSections() noexcept
{
    return kCodexSections;
}

std::vector<LocalGuideEntry> ScanLocalGuides(std::span<const std::filesystem::path> dirs)
{
    std::vector<LocalGuideEntry> out;
    std::set<std::filesystem::path> seen;
    for (const std::filesystem::path& dir : dirs)
    {
        ScanGuideDirectory(dir, seen, out);
    }
    std::ranges::sort(out,
                      [](const LocalGuideEntry& a, const LocalGuideEntry& b)
                      {
                          const std::string la = LowerCaseCopy(a.name);
                          const std::string lb = LowerCaseCopy(b.name);
                          return la != lb ? la < lb : a.path < b.path;
                      });
    return out;
}

std::vector<WrappedGuideLine> WrapMonospaceLines(std::span<const std::string> raw_lines,
                                                 std::size_t max_cols)
{
    const std::size_t cols = std::max(max_cols, kMinWrapCols);
    std::vector<std::string> normalized;
    normalized.reserve(raw_lines.size());
    for (const std::string& line : raw_lines)
    {
        normalized.push_back(NormalizeRawLine(line));
    }
    std::vector<WrappedGuideLine> out;
    for (std::size_t idx = 0U; idx < normalized.size(); ++idx)
    {
        const bool next_rule = idx + 1U < normalized.size() && IsTableRule(normalized[idx + 1U]);
        WrapSingleLine(idx, ParseRawGuideLine(normalized[idx], next_rule), cols, out);
    }
    if (out.empty())
    {
        out.push_back({0U, "", GuideLineKind::Body});
    }
    return out;
}

GuideBookmarks LoadGuideBookmarks(const std::filesystem::path& file)
{
    GuideBookmarks out{};
    if (file.empty())
    {
        return out;
    }
    const auto bytes = core::fs::ReadFileBytes(file);
    if (!bytes)
    {
        return out;
    }
    const std::string_view text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    const toml::parse_result parsed = toml::parse(text);
    if (!parsed)
    {
        return out;
    }
    const toml::table& root = parsed.table();
    if (const auto v = root["last_tab"].value<std::int64_t>())
    {
        out.last_tab = core::math::Clamp(static_cast<int>(*v), 0, 1);
    }
    if (const auto v = root["last_codex_section"].value<std::int64_t>())
    {
        out.last_codex_section =
            core::math::Clamp(static_cast<int>(*v), 0, static_cast<int>(kCodexSections.size()) - 1);
    }
    if (const auto v = root["last_file"].value<std::string>())
    {
        out.last_file = *v;
    }
    if (const toml::table* marks = root["bookmarks"].as_table())
    {
        for (const auto& [k, node] : *marks)
        {
            if (const auto line = node.value<std::int64_t>())
            {
                SetFileScroll(out.file_scroll, k.str(), static_cast<int>(*line));
            }
        }
    }
    return out;
}

bool SaveGuideBookmarks(const std::filesystem::path& file, const GuideBookmarks& bookmarks)
{
    if (file.empty())
    {
        return false;
    }
    constexpr std::size_t kBookmarkHeaderReserve = 128U;
    constexpr std::size_t kBookmarkEntryReserve = 32U;
    std::string content;
    content.reserve(kBookmarkHeaderReserve +
                    (bookmarks.file_scroll.size() * kBookmarkEntryReserve));
    content.append("last_codex_section = ");
    core::string::AppendInt(content, bookmarks.last_codex_section);
    content.append("\nlast_file = ");
    core::toml::AppendString(content, bookmarks.last_file);
    content.append("\nlast_tab = ");
    core::string::AppendInt(content, bookmarks.last_tab);
    content.push_back('\n');
    if (!bookmarks.file_scroll.empty())
    {
        content.append("\n[bookmarks]\n");
        for (const auto& [name, line] : bookmarks.file_scroll)
        {
            core::toml::AppendKey(content, name);
            content.append(" = ");
            core::string::AppendInt(content, line);
            content.push_back('\n');
        }
    }
    const auto* ptr = reinterpret_cast<const std::uint8_t*>(content.data());
    return core::fs::WriteFileAtomic(file, std::span<const std::uint8_t>(ptr, content.size()));
}

void PocketGuideState::Open(std::vector<std::filesystem::path> dirs,
                            std::filesystem::path bookmarks_file)
{
    search_dirs = std::move(dirs);
    bookmarks_path = std::move(bookmarks_file);
    if (!initialized)
    {
        bookmarks = LoadGuideBookmarks(bookmarks_path);
        tab = bookmarks.last_tab == 1 ? PocketGuideTab::LocalGuides : PocketGuideTab::Codex;
        codex_section = core::math::Clamp(bookmarks.last_codex_section, 0,
                                          static_cast<int>(kCodexSections.size()) - 1);
        initialized = true;
    }
    RescanLocalGuides();
    LoadActiveRawLines(*this);
}

void PocketGuideState::RescanLocalGuides()
{
    const std::string prev_name =
        (!files.empty() && file_index >= 0 && std::cmp_less(file_index, files.size()))
            ? files[static_cast<std::size_t>(file_index)].name
            : bookmarks.last_file;
    files = ScanLocalGuides(search_dirs);
    file_index = 0;
    if (!prev_name.empty())
    {
        for (std::size_t i = 0U; i < files.size(); ++i)
        {
            if (files[i].name == prev_name)
            {
                file_index = static_cast<int>(i);
                break;
            }
        }
    }
    if (!files.empty())
    {
        const std::string& name = files[static_cast<std::size_t>(file_index)].name;
        file_scroll = FindFileScroll(bookmarks.file_scroll, name);
    }
    else
    {
        file_scroll = 0;
    }
    loaded_key.clear();
}

void PocketGuideState::FlushBookmarks()
{
    if (!bookmarks_dirty || bookmarks_path.empty())
    {
        return;
    }
    RecordBookmarkState(*this);
    if (SaveGuideBookmarks(bookmarks_path, bookmarks))
    {
        bookmarks_dirty = false;
    }
}

void PocketGuideState::SelectTab(PocketGuideTab next)
{
    if (tab == next)
    {
        return;
    }
    RecordBookmarkState(*this);
    tab = next;
    in_reader = false;
    sidebar_focused = true;
    sidebar_scroll = 0;
    search_active = false;
    search_query.clear();
    search_matches.clear();
    search_cursor = -1;
    if (tab == PocketGuideTab::LocalGuides)
    {
        RescanLocalGuides();
    }
    loaded_key.clear();
    LoadActiveRawLines(*this);
    wrapped_cols = 0U;
    RecordBookmarkState(*this);
}

void PocketGuideState::OpenReader()
{
    in_reader = true;
    sidebar_focused = false;
    search_active = false;
    loaded_key.clear();
    LoadActiveRawLines(*this);
    wrapped_cols = 0U;
    RecordBookmarkState(*this);
}

void PocketGuideState::CloseReader()
{
    in_reader = false;
    sidebar_focused = true;
    search_active = false;
    FlushBookmarks();
}

void PocketGuideState::SelectCodexSection(int index)
{
    const int clamped = core::math::Clamp(index, 0, static_cast<int>(kCodexSections.size()) - 1);
    if (clamped == codex_section && tab == PocketGuideTab::Codex)
    {
        return;
    }
    codex_section = clamped;
    codex_scroll = 0;
    loaded_key.clear();
    LoadActiveRawLines(*this);
    wrapped_cols = 0U;
    RecordBookmarkState(*this);
}

void PocketGuideState::SelectFile(int index)
{
    if (files.empty())
    {
        file_index = 0;
        file_scroll = 0;
        return;
    }
    RecordBookmarkState(*this);
    const int clamped = core::math::Clamp(index, 0, static_cast<int>(files.size()) - 1);
    file_index = clamped;
    const std::string& name = files[static_cast<std::size_t>(clamped)].name;
    file_scroll = FindFileScroll(bookmarks.file_scroll, name);
    loaded_key.clear();
    LoadActiveRawLines(*this);
    wrapped_cols = 0U;
    RecordBookmarkState(*this);
}

void PocketGuideState::SetSearchQuery(std::string query, bool jump_to_first)
{
    if (search_query == query)
    {
        return;
    }
    search_query = std::move(query);
    if (wrapped_cols == 0U)
    {
        EnsureWrapped(kGuideDefaultWrapCols);
    }
    RebuildMatchesInternal(*this, jump_to_first);
}

void PocketGuideState::StepSearchMatch(int delta)
{
    if (search_matches.empty() || delta == 0)
    {
        return;
    }
    const int count = static_cast<int>(search_matches.size());
    if (search_cursor < 0)
    {
        search_cursor = delta > 0 ? 0 : count - 1;
    }
    else
    {
        search_cursor = core::math::PosMod(search_cursor + delta, count);
    }
    SetCurrentScroll(std::max(0, search_matches[static_cast<std::size_t>(search_cursor)] - 2));
}

void PocketGuideState::EnsureWrapped(std::size_t cols)
{
    LoadActiveRawLines(*this);
    const std::size_t target = std::max(cols, kMinWrapCols);
    if (wrapped_cols == target && !wrapped_lines.empty())
    {
        return;
    }
    wrapped_cols = target;
    wrapped_lines = WrapMonospaceLines(raw_lines, target);
    RebuildMatchesInternal(*this, false);
}

int PocketGuideState::CurrentScroll() const noexcept
{
    return tab == PocketGuideTab::Codex ? codex_scroll : file_scroll;
}

void PocketGuideState::SetCurrentScroll(int line)
{
    const int clamped = std::max(0, line);
    if (tab == PocketGuideTab::Codex)
    {
        codex_scroll = clamped;
    }
    else
    {
        if (file_scroll != clamped)
        {
            file_scroll = clamped;
            RecordBookmarkState(*this);
        }
    }
}

int PocketGuideState::MaxScroll(int visible_lines) const noexcept
{
    const int total = (use_markdown && !md_cache.Layout().lines.empty())
                          ? static_cast<int>(md_cache.Layout().lines.size())
                          : static_cast<int>(wrapped_lines.size());
    return std::max(0, total - std::max(1, visible_lines));
}

void PocketGuideState::ScrollBy(int delta_lines)
{
    SetCurrentScroll(CurrentScroll() + delta_lines);
}

namespace
{
void LayoutPocketGuideHeader(PocketGuideLayout& lay, const PocketGuideState& st, float pad) noexcept
{
    constexpr float kTabMaxWidthFrac = 0.24F;
    constexpr float kTabWidthEm = 12.5F;
    constexpr float kBackWidthEm = 6.2F;
    constexpr float kGapPadScale = 0.6F;
    constexpr float kMatchBtnEm = 2.0F;
    constexpr float kSearchFrac = 0.34F;
    constexpr float kMinSearchW = 140.0F;
    const float f = lay.font;
    const float gap = pad * kGapPadScale;
    if (!st.in_reader)
    {
        const float tab_w = std::min(lay.header.W() * kTabMaxWidthFrac, f * kTabWidthEm);
        lay.tabs[0] = {lay.header.x0, lay.header.y0, lay.header.x0 + tab_w, lay.header.y1};
        lay.tabs[1] = {lay.tabs[0].x1 + gap, lay.header.y0, lay.tabs[0].x1 + gap + tab_w,
                       lay.header.y1};
        return;
    }
    const float avail_w = lay.header.W();
    float back_w = f * kBackWidthEm;
    float btn_w = f * kMatchBtnEm;
    const float desired_search_w = std::max(kMinSearchW, avail_w * kSearchFrac);
    const float min_controls_w = back_w + (btn_w * 2.0F) + (gap * 3.0F);
    float search_w = desired_search_w;
    if (min_controls_w + kMinSearchW > avail_w)
    {
        const float max_non_search =
            std::max(0.0F, avail_w - (gap * 3.0F) - std::min(kMinSearchW, avail_w * 0.45F));
        const float raw_non_search = back_w + (btn_w * 2.0F);
        if (raw_non_search > 0.0F)
        {
            const float scale = std::min(1.0F, max_non_search / raw_non_search);
            back_w *= scale;
            btn_w *= scale;
        }
        search_w = std::max(1.0F, avail_w - back_w - (btn_w * 2.0F) - (gap * 3.0F));
    }
    lay.back_btn = {lay.header.x0, lay.header.y0, lay.header.x0 + back_w, lay.header.y1};
    lay.match_next = {lay.header.x1 - btn_w, lay.header.y0, lay.header.x1, lay.header.y1};
    lay.match_prev = {lay.match_next.x0 - gap - btn_w, lay.header.y0, lay.match_next.x0 - gap,
                      lay.header.y1};
    const float search_right = std::max(lay.back_btn.x1 + gap, lay.match_prev.x0 - gap);
    const float search_x0 = std::max(lay.back_btn.x1 + gap, search_right - search_w);
    lay.search_bar = {search_x0, lay.header.y0, std::max(search_x0, search_right), lay.header.y1};
    lay.breadcrumb = {lay.back_btn.x1 + pad, lay.header.y0,
                      std::max(lay.back_btn.x1 + pad, lay.search_bar.x0 - pad), lay.header.y1};
}

void LayoutPocketGuideSidebarRows(PocketGuideLayout& lay, const PocketGuideState& st)
{
    if (st.in_reader)
    {
        return;
    }
    const float row_h = std::ceil(lay.font * kIndexCardEm);
    const float gap = kIndexCardGapPx * lay.ui_scale;
    const float step_h = row_h + gap;
    const int side_count = SidebarCount(st);
    const int side_vis = std::max(1, static_cast<int>((lay.sidebar.H() + gap) / step_h));
    const int side_start =
        core::math::Clamp(st.sidebar_scroll, 0, std::max(0, side_count - side_vis));
    lay.sidebar_rows.reserve(static_cast<std::size_t>(std::min(side_count, side_vis)));
    float ry = lay.sidebar.y0 + kSidebarInsetPx;
    for (int i = side_start; i < side_count && ry + row_h <= lay.sidebar.y1; ++i)
    {
        lay.sidebar_rows.push_back(
            {lay.sidebar.x0 + kSidebarInsetPx, ry, lay.sidebar.x1 - kSidebarInsetPx, ry + row_h});
        ry += step_h;
    }
}

void SelectSidebarItem(PocketGuideState& st, int index, std::size_t wrap_cols)
{
    if (st.tab == PocketGuideTab::Codex)
    {
        st.SelectCodexSection(index);
    }
    else
    {
        st.SelectFile(index);
    }
    st.EnsureWrapped(wrap_cols);
}

bool ApplySearchEdits(PocketGuideState& st, const TextInputEvent& text_ev)
{
    bool changed = false;
    if (text_ev.backspace && !st.search_query.empty())
    {
        std::string_view text = st.search_query;
        core::string::RemoveLastUTF8Codepoint(text);
        st.search_query.resize(text.size());
        changed = true;
    }
    for (const char ch : text_ev.text)
    {
        if (static_cast<unsigned char>(ch) >= kAsciiPrintableMin)
        {
            st.search_query.push_back(ch);
            changed = true;
        }
    }
    return changed;
}

bool HandlePocketGuideSearchInput(PocketGuideState& st, const PocketGuideLayout& lay,
                                  const TextInputEvent& text_ev, NavMask nav_fired,
                                  const Mouse& mouse, int max_scroll, runtime::SkinSfxID* sfx_out)
{
    if (text_ev.escape || (!text_ev.backspace && HasNav(nav_fired, NavKey::Back)))
    {
        st.search_active = false;
        EmitSfx(sfx_out, runtime::SkinSfxID::Cancel);
        return false;
    }
    if (ApplySearchEdits(st, text_ev))
    {
        RebuildMatchesInternal(st, true);
    }
    const bool step_next = text_ev.enter || text_ev.down || HasNav(nav_fired, NavKey::Confirm) ||
                           HasNav(nav_fired, NavKey::Down);
    const bool step_prev = text_ev.up || HasNav(nav_fired, NavKey::Up);
    if (step_next || step_prev)
    {
        st.StepSearchMatch(step_prev ? -1 : 1);
        EmitSfx(sfx_out, runtime::SkinSfxID::Move);
    }
    if (mouse.clicked && !lay.search_bar.Contains(mouse.pos))
    {
        st.search_active = false;
    }
    st.SetCurrentScroll(core::math::Clamp(st.CurrentScroll(), 0, max_scroll));
    return false;
}

bool HandleIndexTabClicks(PocketGuideState& st, const PocketGuideLayout& lay, const Mouse& mouse,
                          runtime::SkinSfxID* sfx_out)
{
    for (int i = 0; i < 2; ++i)
    {
        if (mouse.ClickedIn(lay.tabs[static_cast<std::size_t>(i)]))
        {
            st.SelectTab(i == 0 ? PocketGuideTab::Codex : PocketGuideTab::LocalGuides);
            EmitSfx(sfx_out, runtime::SkinSfxID::Toggle);
            return true;
        }
    }
    return false;
}

void HandleIndexMouseAndWheel(PocketGuideState& st, const PocketGuideLayout& lay,
                              const Mouse& mouse, bool moved, runtime::SkinSfxID* sfx_out)
{
    const int side_count = SidebarCount(st);
    const int side_vis = std::max(1, static_cast<int>(lay.sidebar_rows.size()));
    if (mouse.wheel != 0.0F && side_count > side_vis && lay.sidebar.Contains(mouse.pos))
    {
        const int delta =
            static_cast<int>(std::lround(-mouse.wheel * static_cast<float>(kWheelLines)));
        st.sidebar_scroll = core::math::Clamp(st.sidebar_scroll + delta, 0, side_count - side_vis);
    }
    const int side_start =
        core::math::Clamp(st.sidebar_scroll, 0, std::max(0, side_count - side_vis));
    for (std::size_t i = 0U; i < lay.sidebar_rows.size(); ++i)
    {
        const int idx = side_start + static_cast<int>(i);
        if (mouse.ClickedIn(lay.sidebar_rows[i]))
        {
            SelectSidebarItem(st, idx, lay.wrap_cols);
            st.OpenReader();
            EmitSfx(sfx_out, runtime::SkinSfxID::Open);
            return;
        }
        if (moved && lay.sidebar_rows[i].Contains(mouse.pos))
        {
            SelectSidebarItem(st, idx, lay.wrap_cols);
        }
    }
}

void HandleIndexNav(PocketGuideState& st, const PocketGuideLayout& lay, NavMask nav_fired,
                    runtime::SkinSfxID* sfx_out)
{
    if (const int tab_dir = NavDelta(nav_fired, NavKey::TabPrev, NavKey::TabNext); tab_dir != 0)
    {
        const int next = core::math::PosMod(static_cast<int>(st.tab) + tab_dir, 2);
        st.SelectTab(next == 0 ? PocketGuideTab::Codex : PocketGuideTab::LocalGuides);
        EmitSfx(sfx_out, runtime::SkinSfxID::Toggle);
        return;
    }
    const int side_count = SidebarCount(st);
    if (side_count <= 0)
    {
        return;
    }
    const int side_vis = std::max(1, static_cast<int>(lay.sidebar_rows.size()));
    if (const int dir = NavDelta(nav_fired, NavKey::Up, NavKey::Down); dir != 0)
    {
        const int cur = core::math::PosMod(SidebarSelectedIndex(st) + dir, side_count);
        SelectSidebarItem(st, cur, lay.wrap_cols);
        st.sidebar_scroll = core::math::Clamp(st.sidebar_scroll, std::max(0, cur - side_vis + 1),
                                              std::min(cur, std::max(0, side_count - side_vis)));
        EmitSfx(sfx_out, runtime::SkinSfxID::Move);
    }
    else if (HasNav(nav_fired, NavKey::Confirm) || HasNav(nav_fired, NavKey::Right))
    {
        st.OpenReader();
        EmitSfx(sfx_out, runtime::SkinSfxID::Open);
    }
}

bool HandleReaderHeaderMouse(PocketGuideState& st, const PocketGuideLayout& lay, const Mouse& mouse,
                             runtime::SkinSfxID* sfx_out)
{
    if (mouse.ClickedIn(lay.back_btn))
    {
        st.CloseReader();
        EmitSfx(sfx_out, runtime::SkinSfxID::Cancel);
        return true;
    }
    if (mouse.ClickedIn(lay.search_bar))
    {
        st.search_active = true;
        EmitSfx(sfx_out, runtime::SkinSfxID::Open);
        return true;
    }
    if (mouse.ClickedIn(lay.match_prev) || mouse.ClickedIn(lay.match_next))
    {
        st.StepSearchMatch(mouse.ClickedIn(lay.match_prev) ? -1 : 1);
        EmitSfx(sfx_out, runtime::SkinSfxID::Move);
        return true;
    }
    return false;
}

void StepReaderPageOrMatch(PocketGuideState& st, const PocketGuideLayout& lay,
                           runtime::SkinSfxID* sfx_out)
{
    if (!st.search_matches.empty())
    {
        st.StepSearchMatch(1);
    }
    else
    {
        st.ScrollBy(std::max(kPageStepMin, lay.visible_lines - 2));
    }
    EmitSfx(sfx_out, runtime::SkinSfxID::Move);
}

void HandleReaderNav(PocketGuideState& st, const PocketGuideLayout& lay, NavMask nav_fired,
                     const Mouse& mouse, int max_scroll, runtime::SkinSfxID* sfx_out)
{
    if (mouse.wheel != 0.0F && lay.panel.Contains(mouse.pos))
    {
        st.ScrollBy(static_cast<int>(std::lround(-mouse.wheel * static_cast<float>(kWheelLines))));
    }
    if (const int h_dir = NavDelta(nav_fired, NavKey::Left, NavKey::Right);
        h_dir != 0 && !st.search_matches.empty())
    {
        st.StepSearchMatch(h_dir);
        EmitSfx(sfx_out, runtime::SkinSfxID::Move);
    }
    if (const int v_dir = NavDelta(nav_fired, NavKey::Up, NavKey::Down); v_dir != 0)
    {
        st.ScrollBy(v_dir);
        EmitSfx(sfx_out, runtime::SkinSfxID::Move);
    }
    else if (HasNav(nav_fired, NavKey::First) || HasNav(nav_fired, NavKey::Last))
    {
        st.SetCurrentScroll(HasNav(nav_fired, NavKey::First) ? 0 : max_scroll);
        EmitSfx(sfx_out, runtime::SkinSfxID::Move);
    }
    else if (HasNav(nav_fired, NavKey::Confirm))
    {
        StepReaderPageOrMatch(st, lay, sfx_out);
    }
}

std::string FormatSearchBoxLabel(const PocketGuideState& st)
{
    std::string label;
    if (st.search_active)
    {
        label = std::format("/ {}_", st.search_query);
    }
    else if (!st.search_query.empty())
    {
        label = std::format("/ {}", st.search_query);
    }
    else
    {
        return "/ Search guide...";
    }
    if (!st.search_query.empty())
    {
        const int shown_match = st.search_matches.empty() ? 0 : (st.search_cursor + 1);
        label += std::format("  [{}/{}]", shown_match, st.search_matches.size());
    }
    return label;
}

std::string ActiveReaderBreadcrumb(const PocketGuideState& st)
{
    if (st.tab == PocketGuideTab::Codex)
    {
        const int idx =
            core::math::Clamp(st.codex_section, 0, static_cast<int>(kCodexSections.size()) - 1);
        return std::format("BOF3 Codex > {}", kCodexSections[static_cast<std::size_t>(idx)].title);
    }
    if (st.files.empty())
    {
        return "Local Guides";
    }
    const int idx = core::math::Clamp(st.file_index, 0, static_cast<int>(st.files.size()) - 1);
    return std::format("Local Guides > {}", st.files[static_cast<std::size_t>(idx)].name);
}

void DrawGuideIndexHeader(const Canvas& c, const PocketGuideState& st, const PocketGuideLayout& lay,
                          float pad, float radius, const ui::UITheme& ui_theme)
{
    static constexpr std::array<std::string_view, 2> kTabLabels = {"BOF3 Codex", "Local Guides"};
    for (int i = 0; i < 2; ++i)
    {
        const Rect& tr = lay.tabs[static_cast<std::size_t>(i)];
        const bool active = static_cast<int>(st.tab) == i;
        DrawUIBox(c, tr, ui_theme, kPanelAlpha, radius * kHalf, active);
        const std::string fit = FitUIText(c, kTabLabels[static_cast<std::size_t>(i)], lay.font,
                                          tr.W() - pad, ui_theme, true);
        const Vec2 sz = MeasureUIText(c, fit, lay.font, ui_theme, true);
        DrawUIText(c, {tr.x0 + ((tr.W() - sz.x) * kHalf), tr.y0 + ((tr.H() - sz.y) * kHalf)},
                   lay.font, active ? ui_theme.accent : ui_theme.text_secondary, 1.0F, fit,
                   ui_theme, true, active);
        c.Note(ProbeKind::Label, kTabLabels[static_cast<std::size_t>(i)], tr);
    }
    const std::string_view heading = "Pocket Guide";
    const Vec2 hsz = MeasureUIText(c, heading, lay.font, ui_theme, true);
    DrawUIText(
        c,
        {lay.header.x1 - hsz.x - (pad * kHalf), lay.header.y0 + ((lay.header.H() - hsz.y) * kHalf)},
        lay.font, ui_theme.text_secondary, 1.0F, heading, ui_theme, true);
}

float DrawCategoryPill(const Canvas& c, float x, float cy, std::string_view label,
                       const Color4& color, float font, float scale, const ui::UITheme& ui_theme)
{
    const float pf = font * kPillFontScale;
    const float pad_x = kPillPadXPx * scale;
    const float pill_h = std::max(pf + (kDouble * scale), font * kPillHeightEm);
    const Vec2 tsz = MeasureUIText(c, label, pf, ui_theme, true);
    const float pill_w = tsz.x + (pad_x * kDouble);
    const Rect pill{x, cy - (pill_h * kHalf), x + pill_w, cy + (pill_h * kHalf)};
    c.Fill(pill, Color(color, kPillBgAlpha), kPillRadiusPx * scale);
    c.Border(pill, Color(color, kSidebarActiveAlpha), 1.0F, kPillRadiusPx * scale);
    DrawUIText(c, {pill.x0 + pad_x, pill.y0 + ((pill.H() - tsz.y) * kHalf)}, pf, color, 1.0F, label,
               ui_theme, true);
    return pill_w;
}

void DrawGuideReaderHeader(const Canvas& c, const PocketGuideState& st,
                           const PocketGuideLayout& lay, float pad, float radius,
                           const ui::UITheme& ui_theme)
{
    constexpr float kMinSearchFitPx = 20.0F;
    DrawUIBox(c, lay.back_btn, ui_theme, kPanelAlpha, radius * kHalf, false);
    const Vec2 bsz = MeasureUIText(c, "< Back", lay.font, ui_theme, true);
    DrawUIText(c,
               {lay.back_btn.x0 + ((lay.back_btn.W() - bsz.x) * kHalf),
                lay.back_btn.y0 + ((lay.back_btn.H() - bsz.y) * kHalf)},
               lay.font, ui_theme.text_primary, 1.0F, "< Back", ui_theme, true);
    c.Note(ProbeKind::Label, "guide-back", lay.back_btn);

    float crumb_x = lay.breadcrumb.x0;
    Color4 crumb_color = ui_theme.accent;
    if (st.tab == PocketGuideTab::Codex && !kCodexSections.empty())
    {
        const int idx =
            core::math::Clamp(st.codex_section, 0, static_cast<int>(kCodexSections.size()) - 1);
        const CodexSection& sec = kCodexSections[static_cast<std::size_t>(idx)];
        crumb_color = CodexCategoryColor(sec.category, ui_theme);
        const float mid_y = lay.breadcrumb.y0 + (lay.breadcrumb.H() * kHalf);
        crumb_x += DrawCategoryPill(c, crumb_x, mid_y, CodexCategoryLabel(sec.category),
                                    crumb_color, lay.font, lay.ui_scale, ui_theme) +
                   (pad * kHalf);
    }
    const float crumb_w = std::max(kMinSearchFitPx, lay.breadcrumb.x1 - crumb_x);
    const std::string crumb =
        FitUIText(c, ActiveReaderBreadcrumb(st), lay.font, crumb_w, ui_theme, true);
    const Vec2 csz = MeasureUIText(c, crumb, lay.font, ui_theme, true);
    DrawUIText(c, {crumb_x, lay.breadcrumb.y0 + ((lay.breadcrumb.H() - csz.y) * kHalf)}, lay.font,
               crumb_color, 1.0F, crumb, ui_theme, true);

    const std::string search_text = FormatSearchBoxLabel(st);
    DrawSearchBarBox(c,
                     SearchBarSpec{
                         .bar = lay.search_bar,
                         .prev_btn = lay.match_prev,
                         .next_btn = lay.match_next,
                         .text = search_text,
                         .font = lay.font,
                         .mono_font = lay.mono_font,
                         .pad = pad,
                         .radius = radius * kHalf,
                         .alpha = kPanelAlpha,
                         .active = st.search_active,
                         .has_text = st.search_active || !st.search_query.empty(),
                         .has_matches = !st.search_matches.empty(),
                     },
                     ui_theme);
}

struct BannerInfo
{
    std::string_view badge = "LOCAL";
    Color4 cat_color{};
    std::string_view title = "Local Guides";
    std::string subtitle = "Drop .txt or .md guides into a guides/ folder to read them offline.";
};

BannerInfo ResolveSummaryBannerInfo(const PocketGuideState& st, const ui::UITheme& ui_theme)
{
    BannerInfo info{};
    info.cat_color = ui_theme.info;
    if (st.tab == PocketGuideTab::Codex)
    {
        const int idx =
            core::math::Clamp(st.codex_section, 0, static_cast<int>(kCodexSections.size()) - 1);
        const CodexSection& sec = kCodexSections[static_cast<std::size_t>(idx)];
        info.badge = CodexCategoryLabel(sec.category);
        info.cat_color = CodexCategoryColor(sec.category, ui_theme);
        info.title = sec.title;
        info.subtitle = std::string(sec.subtitle);
        return info;
    }
    if (!st.files.empty())
    {
        const int idx = core::math::Clamp(st.file_index, 0, static_cast<int>(st.files.size()) - 1);
        const LocalGuideEntry& entry = st.files[static_cast<std::size_t>(idx)];
        info.title = entry.name;
        info.subtitle = entry.path.string();
    }
    return info;
}

void DrawGuideSummaryBanner(const Canvas& c, const PocketGuideState& st,
                            const PocketGuideLayout& lay, float pad, float radius,
                            const ui::UITheme& ui_theme)
{
    if (lay.summary_banner.Empty())
    {
        return;
    }
    constexpr float kMinBannerFitPx = 20.0F;
    constexpr float kBannerBorderAlpha = 0.65F;
    constexpr float kBannerRow1Frac = 0.34F;
    constexpr float kBannerRow2Frac = 0.62F;
    constexpr float kBannerGapMul = 0.7F;
    const bool gs = ui_theme.HasGameStyle();
    const BannerInfo info = ResolveSummaryBannerInfo(st, ui_theme);
    const Rect& b = lay.summary_banner;
    const float br = radius * kHalf;
    if (gs)
    {
        DrawGameSubBox(c, b, ui_theme, kBannerBgAlpha, false, true);
    }
    else if (ui_theme.HasSkin())
    {
        DrawThemedPanel(c, b, ui_theme, kBannerBgAlpha, br);
    }
    else
    {
        c.Fill(b, Color(info.cat_color, kBannerBgAlpha), br);
        c.Border(b, Color(info.cat_color, kBannerBorderAlpha), 1.0F, br);
    }
    c.Fill({b.x0, b.y0, b.x0 + (kIndexStripeWidthPx * lay.ui_scale), b.y1}, Color(info.cat_color),
           gs ? 0.0F : br);
    const float text_x = b.x0 + pad + (kIndexStripeWidthPx * lay.ui_scale);
    const float row1_cy = b.y0 + (b.H() * kBannerRow1Frac);
    const float pill_w = DrawCategoryPill(c, text_x, row1_cy, info.badge, info.cat_color, lay.font,
                                          lay.ui_scale, ui_theme);
    const float title_x = text_x + pill_w + (pad * kBannerGapMul);
    const std::string fit_title = FitUIText(
        c, info.title, lay.font, std::max(kMinBannerFitPx, b.x1 - pad - title_x), ui_theme, true);
    const Vec2 tsz = MeasureUIText(c, fit_title, lay.font, ui_theme, true);
    DrawUIText(c, {title_x, row1_cy - (tsz.y * kHalf)}, lay.font, ui_theme.text_primary, 1.0F,
               fit_title, ui_theme, true);
    const std::string fit_sub =
        FitUIText(c, info.subtitle, lay.mono_font, std::max(kMinBannerFitPx, b.x1 - pad - text_x),
                  ui_theme, false);
    DrawUIText(c, {text_x, b.y0 + (b.H() * kBannerRow2Frac)}, lay.mono_font,
               ui_theme.text_secondary, 1.0F, fit_sub, ui_theme, false);
    c.Note(ProbeKind::Region, "pocket_guide_summary", b);
}

struct IndexRowInfo
{
    std::string_view badge = "LOCAL";
    Color4 cat_color{};
    std::string_view title;
    std::string detail;
    std::string count_label;
};

IndexRowInfo ResolveIndexRowInfo(const PocketGuideState& st, int idx, const ui::UITheme& ui_theme)
{
    constexpr std::size_t kBytesPerKib = 1024U;
    IndexRowInfo info{};
    info.cat_color = ui_theme.info;
    if (st.tab == PocketGuideTab::Codex)
    {
        const CodexSection& sec = kCodexSections[static_cast<std::size_t>(idx)];
        info.badge = CodexCategoryLabel(sec.category);
        info.cat_color = CodexCategoryColor(sec.category, ui_theme);
        info.title = sec.title;
        info.detail = std::string(sec.subtitle);
        info.count_label = std::format("{} lines", sec.lines.size());
        return info;
    }
    const LocalGuideEntry& entry = st.files[static_cast<std::size_t>(idx)];
    info.title = entry.name;
    info.detail = entry.path.parent_path().filename().string();
    info.count_label =
        std::format("{} KB", std::max<std::size_t>(1U, entry.byte_size / kBytesPerKib));
    return info;
}

void DrawGuideIndexCardBg(const Canvas& c, const Rect& r, const IndexRowInfo& info, bool sel,
                          float pad, float card_r, float row_line1_frac,
                          const PocketGuideLayout& lay, const ui::UITheme& ui_theme)
{
    if (ui_theme.HasGameStyle())
    {
        DrawGameSubBox(c, r, ui_theme, kSidebarActiveAlpha, sel, false);
        if (sel)
        {
            DrawCursorSprite(c,
                             {r.x0 + pad + (kIndexStripeWidthPx * lay.ui_scale),
                              r.y0 + (r.H() * row_line1_frac)},
                             lay.font, ui_theme, 1.0F);
        }
        return;
    }
    if (ui_theme.HasSkin())
    {
        DrawThemedPanel(c, r, ui_theme, kSidebarActiveAlpha, card_r);
        if (sel)
        {
            DrawFocusFrame(c, r, ui_theme, 1.0F, card_r, true);
        }
        return;
    }
    const Color4 bg = sel ? ui_theme.card_active : ui_theme.card;
    const Color4 border = sel ? info.cat_color : ui_theme.border;
    const float border_w = sel ? kSidebarFocusBorderPx : 1.0F;
    c.Fill(r, Color(bg, kSidebarActiveAlpha), card_r);
    c.Border(r, Color(border), border_w, card_r);
}

void DrawGuideIndexRow(const Canvas& c, const PocketGuideState& st, const Rect& r, int idx,
                       bool sel, float pad, float radius, const PocketGuideLayout& lay,
                       const ui::UITheme& ui_theme)
{
    constexpr float kMinItemFitPx = 40.0F;
    constexpr float kStripeIdleAlpha = 0.72F;
    constexpr float kRowLine1Frac = 0.34F;
    constexpr float kRowLine2Frac = 0.60F;
    constexpr float kRowGapMul = 0.65F;
    const bool gs = ui_theme.HasGameStyle();
    const IndexRowInfo info = ResolveIndexRowInfo(st, idx, ui_theme);
    const float card_r = radius * kSidebarRadiusScale;
    DrawGuideIndexCardBg(c, r, info, sel, pad, card_r, kRowLine1Frac, lay, ui_theme);
    const float stripe_w = kIndexStripeWidthPx * lay.ui_scale;
    c.Fill({r.x0, r.y0, r.x0 + stripe_w, r.y1},
           Color(info.cat_color, sel ? 1.0F : kStripeIdleAlpha), gs ? 0.0F : card_r);
    if (sel)
    {
        c.Note(ProbeKind::Region, "focus", r);
    }
    const float text_x = r.x0 + stripe_w + pad + (gs && sel ? lay.font : 0.0F);
    const Vec2 count_sz = MeasureUIText(c, info.count_label, lay.mono_font, ui_theme, false);
    const float right_x = r.x1 - pad - count_sz.x;
    const float line1_cy = r.y0 + (r.H() * kRowLine1Frac);
    const float pill_w = DrawCategoryPill(c, text_x, line1_cy, info.badge, info.cat_color, lay.font,
                                          lay.ui_scale, ui_theme);
    const float title_x = text_x + pill_w + (pad * kRowGapMul);
    const float title_w = std::max(kMinItemFitPx, right_x - pad - title_x);
    const std::string fit_title = FitUIText(c, info.title, lay.font, title_w, ui_theme, true);
    const Vec2 tsz = MeasureUIText(c, fit_title, lay.font, ui_theme, true);
    DrawUIText(c, {title_x, line1_cy - (tsz.y * kHalf)}, lay.font,
               sel ? info.cat_color : ui_theme.text_primary, 1.0F, fit_title, ui_theme, true);
    DrawUIText(c, {right_x, line1_cy - (count_sz.y * kHalf)}, lay.mono_font, ui_theme.text_muted,
               1.0F, info.count_label, ui_theme, false);
    const float det_w = std::max(kMinItemFitPx, r.x1 - pad - text_x);
    if (!info.detail.empty())
    {
        const std::string fit_det =
            FitUIText(c, info.detail, lay.mono_font, det_w, ui_theme, false);
        DrawUIText(c, {text_x, r.y0 + (r.H() * kRowLine2Frac)}, lay.mono_font,
                   ui_theme.text_secondary, 1.0F, fit_det, ui_theme, false);
    }
}

void DrawPocketGuideIndex(const Canvas& c, const PocketGuideState& st, const PocketGuideLayout& lay,
                          float pad, float radius, const ui::UITheme& ui_theme)
{
    DrawGuideSummaryBanner(c, st, lay, pad, radius, ui_theme);
    DrawUIBox(c, lay.sidebar, ui_theme, kPanelAlpha, radius * kHalf, true);
    const int side_count = SidebarCount(st);
    const int side_sel = SidebarSelectedIndex(st);
    const int side_vis = std::max(1, static_cast<int>(lay.sidebar_rows.size()));
    const int side_start =
        core::math::Clamp(st.sidebar_scroll, 0, std::max(0, side_count - side_vis));
    c.PushClipRect(lay.sidebar, true);
    if (side_count == 0)
    {
        c.Text({lay.sidebar.x0 + pad, lay.sidebar.y0 + pad}, lay.mono_font,
               Color(ui_theme.text_muted),
               "No local guides found. Drop .txt or .md files into a guides/ folder.");
    }
    for (std::size_t i = 0U; i < lay.sidebar_rows.size(); ++i)
    {
        const int idx = side_start + static_cast<int>(i);
        DrawGuideIndexRow(c, st, lay.sidebar_rows[i], idx, idx == side_sel, pad, radius, lay,
                          ui_theme);
    }
    c.PopClipRect();
}

void DrawGuideScrollbar(const Canvas& c, const PocketGuideLayout& lay, int scroll, int max_scroll,
                        int total, const ui::UITheme& ui_theme)
{
    constexpr float kMinThumbPx = 24.0F;
    if (max_scroll <= 0)
    {
        return;
    }
    c.Fill(lay.scrollbar, Color(ui_theme.border, kScrollbarTrackAlpha), kScrollbarRadiusPx);
    const float frac_vis =
        static_cast<float>(lay.visible_lines) / static_cast<float>(std::max(1, total));
    const float thumb_h = std::max(kMinThumbPx, lay.scrollbar.H() * frac_vis);
    const float scroll_frac =
        static_cast<float>(scroll) / static_cast<float>(std::max(1, max_scroll));
    const float thumb_y = lay.scrollbar.y0 + ((lay.scrollbar.H() - thumb_h) * scroll_frac);
    c.Fill({lay.scrollbar.x0, thumb_y, lay.scrollbar.x1, thumb_y + thumb_h},
           Color(ui_theme.accent, kScrollbarThumbAlpha), kScrollbarRadiusPx);
}

void DrawGuideContentLine(const Canvas& c, const PocketGuideLayout& lay,
                          const WrappedGuideLine& wrapped, float y, float pad, bool is_active,
                          const std::string& lower_q, const ui::UITheme& ui_theme)
{
    const std::string& line = wrapped.text;
    const float x0 = lay.content.x0 + pad;
    const float x1 = lay.content.x1 - pad;
    if (wrapped.kind == GuideLineKind::Rule)
    {
        const float rule_y = y + (lay.line_h * kRuleOffsetFrac);
        c.Fill({x0, rule_y, x1, rule_y + kRuleThicknessPx}, Color(ui_theme.accent, kRuleAlpha),
               1.0F);
        return;
    }
    if (wrapped.kind == GuideLineKind::TableRule)
    {
        const float rule_y = y + (lay.line_h * kTableRuleOffsetFrac);
        c.Fill({x0, rule_y, x1, rule_y + kTableRuleThicknessPx},
               Color(ui_theme.border, kTableRuleAlpha), 1.0F);
        return;
    }
    const bool matched = !lower_q.empty() && LineMatchesQuery(line, lower_q);
    if (is_active || matched)
    {
        const float alpha = is_active ? kMatchActiveAlpha : kMatchPassiveAlpha;
        c.Fill({lay.content.x0 + kMatchPadPx, y - 1.0F, lay.content.x1 - kMatchPadPx,
                y + lay.line_h - 1.0F},
               Color(ui_theme.accent, alpha), kMatchRadiusPx);
    }
    if (wrapped.kind == GuideLineKind::Heading)
    {
        const float inset = pad * kHalf;
        c.Fill({lay.content.x0 + inset, y, lay.content.x1 - inset, y + lay.line_h},
               Color(ui_theme.accent, kHeadingFillAlpha), kHeadingFillRadiusPx);
        c.Text({x0, y}, lay.mono_font, Color(ui_theme.accent), line, true);
        return;
    }
    if (wrapped.kind == GuideLineKind::Subheading)
    {
        c.Text({x0, y}, lay.mono_font, Color(ui_theme.accent), line, true);
        return;
    }
    if (wrapped.kind == GuideLineKind::TableHeader)
    {
        c.Text({x0, y}, lay.mono_font, Color(ui_theme.text_secondary), line, true);
        return;
    }
    if (wrapped.kind == GuideLineKind::Bullet)
    {
        c.Text({x0, y}, lay.mono_font, Color(ui_theme.text_primary), line, false);
        return;
    }
    c.Text({x0, y}, lay.mono_font, Color(ui_theme.text_primary), line, false);
}

void DrawPocketGuideMarkdown(const Canvas& c, PocketGuideState& st, const PocketGuideLayout& lay,
                             int scroll, int active_match_line, float pad,
                             const ui::UITheme& ui_theme)
{
    constexpr float kMinWrapWidthPx = 40.0F;
    const Rect inner{lay.content.x0 + pad, lay.content.y0 + pad, lay.content.x1 - pad,
                     lay.content.y1 - (pad * kHalf)};
    const ::ui::MarkdownLayout& md_lay = st.md_cache.EnsureLayout(
        st.raw_markdown, std::max(kMinWrapWidthPx, inner.W()), lay.mono_font, c, ui_theme);
    if (!st.search_query.empty() && st.search_matches.empty())
    {
        st.search_matches = ::ui::FindMarkdownMatches(md_lay, st.search_query);
        st.search_cursor = st.search_matches.empty() ? -1 : std::max(0, st.search_cursor);
    }
    const int md_total = static_cast<int>(md_lay.lines.size());
    const int md_max = st.MaxScroll(lay.visible_lines);
    const int md_scroll = core::math::Clamp(scroll, 0, md_max);
    const float scroll_y = std::cmp_less(md_scroll, md_lay.lines.size())
                               ? md_lay.lines[static_cast<std::size_t>(md_scroll)].y
                               : 0.0F;
    ::ui::DrawMarkdown(c, inner, scroll_y, md_lay, ui_theme, st.search_query, active_match_line);
    DrawGuideScrollbar(c, lay, md_scroll, md_max, md_total, ui_theme);
}

void DrawPocketGuideContent(const Canvas& c, PocketGuideState& st, const PocketGuideLayout& lay,
                            int scroll, int max_scroll, float pad, float radius,
                            const ui::UITheme& ui_theme)
{
    DrawUIBox(c, lay.content, ui_theme, kPanelAlpha, radius * kHalf, !st.search_active);
    const int active_match_line =
        (st.search_cursor >= 0 && std::cmp_less(st.search_cursor, st.search_matches.size()))
            ? st.search_matches[static_cast<std::size_t>(st.search_cursor)]
            : -1;
    if (st.use_markdown)
    {
        DrawPocketGuideMarkdown(c, st, lay, scroll, active_match_line, pad, ui_theme);
        return;
    }
    c.PushClipRect(lay.content, true);
    const std::string lower_q = LowerCaseCopy(st.search_query);
    const int total = static_cast<int>(st.wrapped_lines.size());
    float y = lay.content.y0 + pad;
    for (int i = scroll; i < total && y + lay.line_h <= lay.content.y1 - (pad * kHalf); ++i)
    {
        DrawGuideContentLine(c, lay, st.wrapped_lines[static_cast<std::size_t>(i)], y, pad,
                             i == active_match_line, lower_q, ui_theme);
        y += lay.line_h;
    }
    c.PopClipRect();
    DrawGuideScrollbar(c, lay, scroll, max_scroll, total, ui_theme);
}

bool UpdatePocketGuideIndex(PocketGuideState& st, const PocketGuideLayout& lay, NavMask nav_fired,
                            const Mouse& mouse, bool moved, runtime::SkinSfxID* sfx_out)
{
    if (mouse.right_clicked || HasNav(nav_fired, NavKey::Back))
    {
        st.FlushBookmarks();
        EmitSfx(sfx_out, runtime::SkinSfxID::Cancel);
        return true;
    }
    if (!HandleIndexTabClicks(st, lay, mouse, sfx_out))
    {
        HandleIndexMouseAndWheel(st, lay, mouse, moved, sfx_out);
        HandleIndexNav(st, lay, nav_fired, sfx_out);
    }
    return false;
}

bool UpdatePocketGuideReader(PocketGuideState& st, const PocketGuideLayout& lay,
                             const TextInputEvent& text_ev, NavMask nav_fired, const Mouse& mouse,
                             runtime::SkinSfxID* sfx_out)
{
    st.EnsureWrapped(lay.wrap_cols);
    const int max_scroll = st.MaxScroll(lay.visible_lines);
    if (st.search_active)
    {
        return HandlePocketGuideSearchInput(st, lay, text_ev, nav_fired, mouse, max_scroll,
                                            sfx_out);
    }
    if (mouse.right_clicked || HasNav(nav_fired, NavKey::Back))
    {
        st.CloseReader();
        EmitSfx(sfx_out, runtime::SkinSfxID::Cancel);
        return false;
    }
    if (HasNav(nav_fired, NavKey::Search))
    {
        st.search_active = true;
        EmitSfx(sfx_out, runtime::SkinSfxID::Open);
        return false;
    }
    if (!HandleReaderHeaderMouse(st, lay, mouse, sfx_out))
    {
        HandleReaderNav(st, lay, nav_fired, mouse, max_scroll, sfx_out);
    }
    st.SetCurrentScroll(core::math::Clamp(st.CurrentScroll(), 0, st.MaxScroll(lay.visible_lines)));
    return false;
}

struct GuideFooterInfo
{
    std::string status;
    std::span<const HintSpec> hints;
};

GuideFooterInfo DrawPocketGuideBody(const Canvas& c, PocketGuideState& st,
                                    const PocketGuideLayout& lay, Device device, float pad,
                                    float radius, const ui::UITheme& ui_theme)
{
    if (!st.in_reader)
    {
        DrawGuideIndexHeader(c, st, lay, pad, radius, ui_theme);
        DrawPocketGuideIndex(c, st, lay, pad, radius, ui_theme);
        const int count = SidebarCount(st);
        std::string status = st.tab == PocketGuideTab::Codex ? std::format("{} sections", count)
                                                             : std::format("{} guides", count);
        return {std::move(status), std::span(kGuideIndexHints).subspan(count == 0 ? 2U : 0U)};
    }
    st.EnsureWrapped(lay.wrap_cols);
    const int max_scroll = st.MaxScroll(lay.visible_lines);
    const int scroll = core::math::Clamp(st.CurrentScroll(), 0, max_scroll);
    DrawGuideReaderHeader(c, st, lay, pad, radius, ui_theme);
    DrawPocketGuideContent(c, st, lay, scroll, max_scroll, pad, radius, ui_theme);
    if (st.search_active)
    {
        return {{}, std::span(kGuideSearchHints).subspan(st.search_matches.empty() ? 2U : 0U)};
    }
    if (max_scroll == 0)
    {
        return {{}, std::span(kGuideHints).subspan(2U, 2U)};
    }
    const int line_count = std::max(1, (st.use_markdown && !st.md_cache.Layout().lines.empty())
                                           ? static_cast<int>(st.md_cache.Layout().lines.size())
                                           : static_cast<int>(st.wrapped_lines.size()));
    const int progress_pct =
        max_scroll > 0
            ? static_cast<int>(std::lround(
                  (static_cast<float>(scroll) / static_cast<float>(max_scroll)) * kPercentScale))
            : 100;
    return {
        std::format("Line {}/{} ({}%)", scroll + 1, line_count, progress_pct),
        std::span(kGuideHints)
            .first(device == Device::Keyboard ? kGuideHints.size() : kGuideHints.size() - 1U),
    };
}

bool ClickedOutsidePanel(const Rect& panel, const Mouse& mouse) noexcept
{
    if (!mouse.clicked || mouse.pos.x < 0.0F || panel.Contains(mouse.pos))
    {
        return false;
    }
    return mouse.press_pos.x < 0.0F || !panel.Contains(mouse.press_pos);
}
} // namespace

std::string_view CodexCategoryLabel(CodexCategory category) noexcept
{
    switch (category)
    {
    case CodexCategory::Start:
        return "START";
    case CodexCategory::World:
        return "WORLD";
    case CodexCategory::Dragons:
        return "DRAGONS";
    case CodexCategory::Masters:
        return "MASTERS";
    case CodexCategory::Combat:
        return "COMBAT";
    case CodexCategory::Gear:
        return "GEAR";
    case CodexCategory::SideQuests:
        return "SIDE QUESTS";
    case CodexCategory::Enhanced:
        return "ENHANCED";
    }
    return "START";
}

Color4 CodexCategoryColor(CodexCategory category, const ui::UITheme& ui_theme) noexcept
{
    switch (category)
    {
    case CodexCategory::Start:
        return ui_theme.accent;
    case CodexCategory::World:
        return ui_theme.info;
    case CodexCategory::Dragons:
        return kCategoryDragonViolet;
    case CodexCategory::Masters:
        return ui_theme.success;
    case CodexCategory::Combat:
        return kCategoryCombatCrimson;
    case CodexCategory::Gear:
        return ui_theme.warning;
    case CodexCategory::SideQuests:
        return kCategorySideTeal;
    case CodexCategory::Enhanced:
        return kCategoryEnhancedCyan;
    }
    return ui_theme.accent;
}

namespace
{
void LayoutPocketGuideBody(PocketGuideLayout& lay, const PocketGuideState& st, float pad,
                           float body_y0, float body_y1)
{
    constexpr float kSummaryMaxBodyFrac = 0.35F;
    lay.scrollbar = {lay.panel.x1 - pad - (kScrollbarWidthPx * lay.ui_scale), body_y0,
                     lay.panel.x1 - pad, body_y1};
    if (!st.in_reader)
    {
        const float banner_h = std::ceil(lay.font * kSummaryBannerEm);
        const float clamped_banner_h =
            std::min(banner_h, std::max(0.0F, (body_y1 - body_y0) * kSummaryMaxBodyFrac));
        lay.summary_banner = {lay.panel.x0 + pad, body_y0, lay.panel.x1 - pad,
                              body_y0 + clamped_banner_h};
        const float list_y0 = std::min(body_y1, lay.summary_banner.y1 + (pad * kHalf));
        lay.sidebar = {lay.panel.x0 + pad, list_y0, lay.panel.x1 - pad, body_y1};
        LayoutPocketGuideSidebarRows(lay, st);
        return;
    }
    lay.content = {lay.panel.x0 + pad, body_y0, lay.scrollbar.x0 - (pad * kHalf), body_y1};
}
} // namespace

PocketGuideLayout ComputePocketGuideLayout(const Canvas& c, const PocketGuideState& st,
                                           const ui::UITheme& ui_theme)
{
    constexpr float kHeaderEm = 2.1F;
    constexpr float kFooterEm = 1.65F;
    constexpr float kMinContentInnerPx = 60.0F;
    constexpr float kGameFramePadPx = 11.0F;
    PocketGuideLayout lay{};
    const UIFrame& fr = c.Frame();
    const Rect safe = fr.Safe();
    lay.ui_scale = fr.scale;
    const float m = c.PxX(kMarginPx);
    const float pad =
        ui_theme.HasGameStyle()
            ? std::max(c.PxY(kPadPx), static_cast<float>(GamePixelScale(c)) * kGameFramePadPx)
            : c.PxY(kPadPx);
    lay.font = c.FontPx(kFontPx);
    lay.mono_font = c.FontPx(kMonoFontPx);
    lay.line_h = std::ceil(lay.mono_font * kLineStepFrac);
    lay.panel = {safe.x0 + m, safe.y0 + m, safe.x1 - m, safe.y1 - m};
    lay.header = {lay.panel.x0 + pad, lay.panel.y0 + pad, lay.panel.x1 - pad,
                  lay.panel.y0 + pad + (lay.font * kHeaderEm)};
    lay.footer = {lay.panel.x0 + pad, lay.panel.y1 - pad - (lay.font * kFooterEm),
                  lay.panel.x1 - pad, lay.panel.y1 - pad};
    LayoutPocketGuideHeader(lay, st, pad);
    const float body_y0 = lay.header.y1 + pad;
    const float body_y1 = std::max(body_y0 + lay.line_h, lay.footer.y0 - pad);
    LayoutPocketGuideBody(lay, st, pad, body_y0, body_y1);
    const float content_w = st.in_reader ? lay.content.W() : lay.sidebar.W();
    const float inner_w = std::max(kMinContentInnerPx, content_w - (pad * kDouble));
    const float measured_m = c.Measure("M", lay.mono_font).x;
    const float cell_w = measured_m > 1.0F ? measured_m : lay.mono_font * kMonoAdvanceRatio;
    lay.wrap_cols = std::max(kMinWrapCols, static_cast<std::size_t>(inner_w / cell_w));
    const float body_h = std::max(lay.line_h, body_y1 - body_y0);
    lay.visible_lines = std::max(1, static_cast<int>((body_h - (pad * kDouble)) / lay.line_h));
    (void)ui_theme;
    return lay;
}

bool UpdatePocketGuide(const Canvas& c, PocketGuideState& st, const TextInputEvent& text_ev,
                       NavMask nav_fired, const Mouse& mouse, const ui::UITheme& ui_theme,
                       runtime::SkinSfxID* sfx_out)
{
    const PocketGuideLayout lay = ComputePocketGuideLayout(c, st, ui_theme);
    const bool moved = mouse.pos.x != st.last_mouse.x || mouse.pos.y != st.last_mouse.y;
    st.last_mouse = mouse.pos;
    if (ClickedOutsidePanel(lay.panel, mouse))
    {
        st.search_active = false;
        st.FlushBookmarks();
        EmitSfx(sfx_out, runtime::SkinSfxID::Cancel);
        return true;
    }
    if (!st.in_reader)
    {
        return UpdatePocketGuideIndex(st, lay, nav_fired, mouse, moved, sfx_out);
    }
    return UpdatePocketGuideReader(st, lay, text_ev, nav_fired, mouse, sfx_out);
}

void DrawPocketGuide(const Canvas& c, PocketGuideState& st, Device device,
                     const Keybindings& bindings, const ui::UITheme& ui_theme)
{
    constexpr float kGameFramePadPx = 11.0F;
    const PocketGuideLayout lay = ComputePocketGuideLayout(c, st, ui_theme);
    const float radius = lay.font * kRadiusFrac;
    const float pad =
        ui_theme.HasGameStyle()
            ? std::max(c.Px(kPadPx), static_cast<float>(GamePixelScale(c)) * kGameFramePadPx)
            : c.Px(kPadPx);

    c.Fill(c.Frame().Window(), Color(Color4{0.0F, 0.0F, 0.0F, kScrimAlpha}));
    DrawThemedPanel(c, lay.panel, ui_theme, kPanelAlpha, radius);
    c.Note(ProbeKind::Region, "pocket_guide", lay.panel);

    const GuideFooterInfo footer = DrawPocketGuideBody(c, st, lay, device, pad, radius, ui_theme);
    DrawFooterHintBar(c,
                      FooterHintBarSpec{
                          .area = lay.footer,
                          .font = lay.font,
                          .hint_font = lay.font * kFooterHintFontScale,
                          .status_font = lay.mono_font,
                          .alpha = 1.0F,
                          .pad = pad,
                          .hints = footer.hints,
                          .status = footer.status,
                          .probe_name = "pocket_guide_footer",
                          .draw_box = false,
                      },
                      device, bindings, ui_theme);
}

} // namespace ui
