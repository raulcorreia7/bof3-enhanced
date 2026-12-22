#pragma once

#include "base/geometry.h"
#include "ui/toolkit/canvas.h"
#include "ui/toolkit/draw_backend.h"
#include "ui/toolkit/texture_bank.h"
#include "ui/toolkit/theme.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ui
{

class MarkdownLayoutCache;
class UIDataStore;

enum class NodeKind : std::uint8_t
{
    VStack = 0,
    HStack,
    Grid,
    ZStack,
    ScrollView,
    Panel,
    Card,
    Banner,
    Text,
    Badge,
    Image,
    ProgressBar,
    Button,
    TabStrip,
    Divider,
    Spacer,
    Markdown,
};

enum class Align : std::uint8_t
{
    Start = 0,
    Center,
    End,
    Stretch,
};

enum class Tone : std::uint8_t
{
    Neutral = 0,
    Accent,
    Info,
    Success,
    Warning,
    Error,
};

enum class Breakpoint : std::uint8_t
{
    Compact = 0,
    Standard,
    Wide,
    Ultrawide,
};

struct ResponsiveMetrics
{
    core::Rect safe{};
    Breakpoint breakpoint = Breakpoint::Standard;
    int recommended_columns = 2;
    float aspect_ratio = 16.0F / 9.0F;
    float font_scale = 1.0F;
    float margin_px = 16.0F;
    bool portrait = false;
};

[[nodiscard]] ResponsiveMetrics ComputeResponsiveMetrics(const ui::UIFrame& frame) noexcept;

struct Insets
{
    float left = 0.0F;
    float top = 0.0F;
    float right = 0.0F;
    float bottom = 0.0F;

    [[nodiscard]] static constexpr Insets All(float px) noexcept { return {px, px, px, px}; }

    [[nodiscard]] static constexpr Insets XY(float x, float y) noexcept { return {x, y, x, y}; }

    [[nodiscard]] constexpr float Horizontal() const noexcept { return left + right; }

    [[nodiscard]] constexpr float Vertical() const noexcept { return top + bottom; }
};

struct LayoutStyle
{
    float width = -1.0F;
    float height = -1.0F;
    float min_w = 0.0F;
    float min_h = 0.0F;
    float max_w = std::numeric_limits<float>::infinity();
    float max_h = std::numeric_limits<float>::infinity();
    float flex_grow = 0.0F;
    float flex_shrink = 1.0F;
    float aspect_ratio = 0.0F;
    float gap = 0.0F;
    Insets padding{};
    Align align_items = Align::Stretch;
    Align justify = Align::Start;
    int columns = 2;
    float scroll_y = 0.0F;
};

struct UINode
{
    NodeKind kind = NodeKind::VStack;
    std::string id;
    std::string text;
    std::string subtitle;
    std::string sprite_name;
    std::string action_id;
    std::string visible_when;
    std::string enabled_when;
    std::vector<std::string> tabs;
    int active_tab = 0;
    float value = 0.0F;
    float font_px = 0.0F;
    bool bold = false;
    bool focused = false;
    bool hovered = false;
    bool disabled = false;
    bool visible = true;
    bool elevated = false;
    bool indeterminate = false;
    Tone tone = Tone::Neutral;
    ImageFit image_fit = ImageFit::Contain;
    LayoutStyle style{};
    std::vector<UINode> children;

    UINode& ID(std::string v)
    {
        id = std::move(v);
        return *this;
    }

    UINode& Pad(Insets p)
    {
        style.padding = p;
        return *this;
    }

    UINode& Pad(float px)
    {
        style.padding = Insets::All(px);
        return *this;
    }

    UINode& Gap(float px)
    {
        style.gap = px;
        return *this;
    }

    UINode& Flex(float grow, float shrink = 1.0F)
    {
        style.flex_grow = grow;
        style.flex_shrink = shrink;
        return *this;
    }

    UINode& Size(float w, float h)
    {
        style.width = w;
        style.height = h;
        return *this;
    }

    UINode& MinSize(float w, float h)
    {
        style.min_w = w;
        style.min_h = h;
        return *this;
    }

    UINode& MaxSize(float w, float h)
    {
        style.max_w = w;
        style.max_h = h;
        return *this;
    }

    UINode& Aspect(float ratio)
    {
        style.aspect_ratio = ratio;
        return *this;
    }

    UINode& AlignItems(Align a)
    {
        style.align_items = a;
        return *this;
    }

    UINode& Columns(int cols)
    {
        style.columns = cols;
        return *this;
    }

    UINode& ScrollY(float sy)
    {
        style.scroll_y = sy;
        return *this;
    }

    UINode& WithTone(Tone t)
    {
        tone = t;
        return *this;
    }

    UINode& Sprite(std::string name, ImageFit fit = ImageFit::Contain)
    {
        sprite_name = std::move(name);
        image_fit = fit;
        return *this;
    }

    UINode& Action(std::string act)
    {
        action_id = std::move(act);
        return *this;
    }

    UINode& Subtitle(std::string sub)
    {
        subtitle = std::move(sub);
        return *this;
    }

    UINode& FontPx(float px, bool is_bold = false)
    {
        font_px = px;
        bold = is_bold;
        return *this;
    }

    UINode& Focused(bool f = true)
    {
        focused = f;
        return *this;
    }

    UINode& Hovered(bool h = true)
    {
        hovered = h;
        return *this;
    }

    UINode& Disabled(bool d = true)
    {
        disabled = d;
        return *this;
    }

    UINode& Elevated(bool e = true)
    {
        elevated = e;
        return *this;
    }

    UINode& VisibleWhen(std::string expr)
    {
        visible_when = std::move(expr);
        return *this;
    }

    UINode& EnabledWhen(std::string expr)
    {
        enabled_when = std::move(expr);
        return *this;
    }

    UINode& Add(UINode child)
    {
        children.push_back(std::move(child));
        return *this;
    }
};

// Concise declarative builder helpers.
UINode VStack(std::vector<UINode> children = {}, float gap = 8.0F, Insets pad = {});
UINode HStack(std::vector<UINode> children = {}, float gap = 8.0F, Insets pad = {});
UINode Grid(int columns, std::vector<UINode> children = {}, float gap = 10.0F, Insets pad = {});
UINode ZStack(std::vector<UINode> children = {}, Insets pad = {});
UINode ScrollView(std::vector<UINode> children = {}, float scroll_y = 0.0F, float gap = 8.0F);
UINode Panel(std::vector<UINode> children = {}, Insets pad = Insets::All(12.0F), float gap = 8.0F);
UINode Card(std::string title, std::string subtitle = {}, std::vector<UINode> children = {},
            Tone tone = Tone::Neutral);
UINode Banner(std::string title, std::string subtitle = {}, std::string sprite_name = {},
              Tone tone = Tone::Accent);
UINode Text(std::string text, float font_px = 0.0F, bool bold = false, Tone tone = Tone::Neutral);
UINode Badge(std::string label, Tone tone = Tone::Info);
UINode Image(std::string sprite_name, ImageFit fit = ImageFit::Contain, float aspect_ratio = 0.0F);
UINode ProgressBar(float fraction, std::string label = {}, Tone tone = Tone::Accent,
                   bool indeterminate = false);
UINode Button(std::string label, std::string action_id = {}, Tone tone = Tone::Accent,
              bool focused = false);
UINode TabStrip(std::vector<std::string> tabs, int active_tab = 0);
UINode Divider(float thickness = 1.0F);
UINode Spacer(float size = 0.0F, float flex_grow = 1.0F);
UINode Markdown(std::string source, float font_px = 0.0F);

struct DetailCardBadge
{
    std::string label;
    Tone tone = Tone::Accent;
    std::string id{};
};

struct DetailCardSpec
{
    std::string id{};
    std::string title;
    std::string subtitle{};
    std::vector<DetailCardBadge> badges{};
    std::string banner_sprite{};
    std::string thumbnail_sprite{};
    std::string markdown{};
    Tone tone = Tone::Accent;
    bool elevated = true;
};

[[nodiscard]] UINode DetailCard(const DetailCardSpec& spec);
void DrawDetailCard(const ui::Canvas& canvas, const core::Rect& bounds, const DetailCardSpec& spec,
                    const ui::UITheme& theme, const UITextureBank* textures = nullptr,
                    MarkdownLayoutCache* md_cache = nullptr);

struct LayoutBox
{
    const UINode* node = nullptr;
    core::Rect rect{};
    core::Rect clip_rect{};
    core::Vec2 content_size{};
    int depth = 0;
    bool visible = true;
    bool enabled = true;
    bool clipped_out = false;
};

struct LayoutResult
{
    std::vector<LayoutBox> boxes;
    std::vector<const UINode*> scratch_nodes;
    std::vector<core::Vec2> scratch_sizes;
    std::string scratch_text;

    void Clear() noexcept
    {
        boxes.clear();
        scratch_nodes.clear();
        scratch_sizes.clear();
        scratch_text.clear();
    }

    [[nodiscard]] const LayoutBox* FindByID(std::string_view id) const noexcept;
    [[nodiscard]] const LayoutBox* FindForNode(const UINode* node) const noexcept;
};

struct LayoutContext
{
    const ui::Canvas* canvas = nullptr;
    const ui::UITheme* theme = nullptr;
    const UIDataStore* store = nullptr;
    MarkdownLayoutCache* md_cache = nullptr;
    float base_font_px = 15.0F;
    float scale = 1.0F;
};

// Reusable workspace eliminates per-frame heap allocations on steady-state layout passes.
void ComputeLayout(const UINode& root, const core::Rect& bounds, const LayoutContext& ctx,
                   LayoutResult& out);

[[nodiscard]] LayoutResult ComputeLayout(const UINode& root, const core::Rect& bounds,
                                         const LayoutContext& ctx);

void RenderUITree(const ui::Canvas& canvas, const UINode& root, const LayoutResult& layout,
                  const ui::UITheme& theme, const UITextureBank* textures = nullptr,
                  const UIDataStore* store = nullptr, MarkdownLayoutCache* md_cache = nullptr);

static_assert(sizeof(NodeKind) == 1U);
static_assert(sizeof(Align) == 1U);
static_assert(sizeof(Tone) == 1U);
static_assert(sizeof(Breakpoint) == 1U);
static_assert(sizeof(Insets) == 16U);

} // namespace ui
