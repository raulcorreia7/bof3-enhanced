#pragma once

#include "engine/input/keybindings.h"
#include "runtime/ui_skin.h"
#include "ui/screens/menu.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/draw_backend.h"
#include "ui/toolkit/markdown.h"
#include "ui/toolkit/prompts.h"
#include "ui/toolkit/texture_bank.h"
#include "ui/toolkit/theme.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace ui
{

enum class PocketGuideTab : std::uint8_t
{
    Codex = 0,
    LocalGuides = 1,
};

enum class CodexCategory : std::uint8_t
{
    Start = 0,
    World,
    Dragons,
    Masters,
    Combat,
    Gear,
    SideQuests,
    Enhanced,
};

struct CodexSection
{
    std::string_view id;
    std::string_view title;
    std::string_view subtitle;
    CodexCategory category = CodexCategory::Start;
    std::span<const std::string_view> lines{};
};

struct LocalGuideEntry
{
    std::string name;
    std::filesystem::path path;
    std::size_t byte_size = 0U;
};

enum class GuideLineKind : std::uint8_t
{
    Body = 0,
    Heading,
    Subheading,
    Bullet,
    TableHeader,
    TableRule,
    Rule,
};

struct WrappedGuideLine
{
    std::size_t source_line = 0U;
    std::string text;
    GuideLineKind kind = GuideLineKind::Body;
};

struct GuideBookmarks
{
    int last_tab = 0;
    int last_codex_section = 0;
    std::string last_file;
    std::map<std::string, int, std::less<>> file_scroll;
};

inline constexpr float kGuideDefaultFontPx = 15.0F;
inline constexpr float kGuideDefaultMonoFontPx = 13.0F;
inline constexpr float kGuideDefaultLineHeightPx = 18.0F;
inline constexpr std::size_t kGuideDefaultWrapCols = 72U;

struct PocketGuideLayout
{
    Rect panel;
    Rect header;
    Rect back_btn;
    std::array<Rect, 2> tabs{};
    Rect breadcrumb;
    Rect search_bar;
    Rect match_prev;
    Rect match_next;
    Rect summary_banner;
    Rect sidebar;
    Rect content;
    Rect scrollbar;
    Rect footer;
    std::vector<Rect> sidebar_rows;
    float ui_scale = 1.0F;
    float font = kGuideDefaultFontPx;
    float mono_font = kGuideDefaultMonoFontPx;
    float line_h = kGuideDefaultLineHeightPx;
    int visible_lines = 1;
    std::size_t wrap_cols = kGuideDefaultWrapCols;
};

struct PocketGuideState
{
    PocketGuideTab tab = PocketGuideTab::Codex;
    bool in_reader = false;
    bool sidebar_focused = true;
    int codex_section = 0;
    int codex_scroll = 0;
    int file_index = 0;
    int file_scroll = 0;
    int sidebar_scroll = 0;
    bool search_active = false;
    std::string search_query;
    std::vector<int> search_matches;
    int search_cursor = -1;
    std::vector<std::filesystem::path> search_dirs;
    std::vector<LocalGuideEntry> files;
    std::vector<std::string> raw_lines;
    std::vector<WrappedGuideLine> wrapped_lines;
    std::size_t wrapped_cols = 0U;
    std::string raw_markdown;
    bool use_markdown = false;
    ::ui::MarkdownLayoutCache md_cache;
    const ::ui::UITextureBank* textures = nullptr;
    std::string loaded_key;
    std::filesystem::path bookmarks_path;
    GuideBookmarks bookmarks;
    bool bookmarks_dirty = false;
    bool initialized = false;
    Vec2 last_mouse{-1.0F, -1.0F};

    void Open(std::vector<std::filesystem::path> dirs, std::filesystem::path bookmarks_file);
    void RescanLocalGuides();
    void FlushBookmarks();
    void SelectTab(PocketGuideTab next);
    void SelectCodexSection(int index);
    void SelectFile(int index);
    void OpenReader();
    void CloseReader();
    void SetSearchQuery(std::string query, bool jump_to_first = true);
    void StepSearchMatch(int delta);
    void EnsureWrapped(std::size_t cols);
    void ScrollBy(int delta_lines);
    [[nodiscard]] int CurrentScroll() const noexcept;
    void SetCurrentScroll(int line);
    [[nodiscard]] int MaxScroll(int visible_lines) const noexcept;
};

[[nodiscard]] std::span<const CodexSection> BuiltInCodexSections() noexcept;
[[nodiscard]] std::string_view CodexCategoryLabel(CodexCategory category) noexcept;
[[nodiscard]] ui::Color4 CodexCategoryColor(CodexCategory category,
                                            const ui::UITheme& ui_theme) noexcept;
[[nodiscard]] std::vector<LocalGuideEntry>
ScanLocalGuides(std::span<const std::filesystem::path> dirs);
[[nodiscard]] std::vector<WrappedGuideLine>
WrapMonospaceLines(std::span<const std::string> raw_lines, std::size_t max_cols);
[[nodiscard]] GuideBookmarks LoadGuideBookmarks(const std::filesystem::path& file);
bool SaveGuideBookmarks(const std::filesystem::path& file, const GuideBookmarks& bookmarks);

[[nodiscard]] PocketGuideLayout
ComputePocketGuideLayout(const Canvas& c, const PocketGuideState& st,
                         const ui::UITheme& ui_theme = ui::MakeNeutralTheme());

// Returns true when the user requests closing the Pocket Guide.
[[nodiscard]] bool UpdatePocketGuide(const Canvas& c, PocketGuideState& st,
                                     const TextInputEvent& text_ev, NavMask nav_fired,
                                     const Mouse& mouse,
                                     const ui::UITheme& ui_theme = ui::MakeNeutralTheme(),
                                     runtime::SkinSfxID* sfx_out = nullptr);

void DrawPocketGuide(const Canvas& c, PocketGuideState& st, Device device,
                     const runtime::Keybindings& bindings,
                     const ui::UITheme& ui_theme = ui::MakeNeutralTheme());

} // namespace ui
