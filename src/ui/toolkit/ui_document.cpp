#include "ui/toolkit/ui_document.h"

#include "base/fs/fs.h"
#include "base/text/strings.h"
#include "ui/toolkit/texture_bank.h"
#include "ui/toolkit/ui_node.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace ui
{
namespace
{

constexpr int kMaxDocumentDepth = 32;
constexpr int kMaxColumns = 16;
constexpr std::size_t kPadArrayXY = 2U;
constexpr std::size_t kPadArrayLTRB = 4U;
constexpr float kMinNodeValue = -100000.0F;

template <typename EnumT, std::size_t N> struct EnumEntry
{
    std::string_view key;
    EnumT value;
};

template <typename EnumT, std::size_t N>
std::optional<EnumT> LookupEnum(const std::array<EnumEntry<EnumT, N>, N>& table,
                                std::string_view name)
{
    const std::string lower = core::LowerAscii(name);
    const auto it = std::ranges::find(table, lower, &EnumEntry<EnumT, N>::key);
    return it == table.end() ? std::nullopt : std::optional<EnumT>(it->value);
}

constexpr std::array<EnumEntry<NodeKind, 21>, 21> kNodeKinds = {{
    {"vstack", NodeKind::VStack},
    {"hstack", NodeKind::HStack},
    {"grid", NodeKind::Grid},
    {"zstack", NodeKind::ZStack},
    {"scrollview", NodeKind::ScrollView},
    {"scroll_view", NodeKind::ScrollView},
    {"panel", NodeKind::Panel},
    {"card", NodeKind::Card},
    {"banner", NodeKind::Banner},
    {"text", NodeKind::Text},
    {"badge", NodeKind::Badge},
    {"image", NodeKind::Image},
    {"progressbar", NodeKind::ProgressBar},
    {"progress_bar", NodeKind::ProgressBar},
    {"progress", NodeKind::ProgressBar},
    {"button", NodeKind::Button},
    {"tabstrip", NodeKind::TabStrip},
    {"tab_strip", NodeKind::TabStrip},
    {"tabs", NodeKind::TabStrip},
    {"divider", NodeKind::Divider},
    {"spacer", NodeKind::Spacer},
}};

constexpr std::array<EnumEntry<Align, 10>, 10> kAlignNames = {{
    {"start", Align::Start},
    {"left", Align::Start},
    {"top", Align::Start},
    {"center", Align::Center},
    {"middle", Align::Center},
    {"end", Align::End},
    {"right", Align::End},
    {"bottom", Align::End},
    {"stretch", Align::Stretch},
    {"fill", Align::Stretch},
}};

constexpr std::array<EnumEntry<Tone, 7>, 7> kToneNames = {{
    {"neutral", Tone::Neutral},
    {"accent", Tone::Accent},
    {"info", Tone::Info},
    {"success", Tone::Success},
    {"warning", Tone::Warning},
    {"error", Tone::Error},
    {"danger", Tone::Error},
}};

constexpr std::array<EnumEntry<ImageFit, 4>, 4> kImageFitNames = {{
    {"stretch", ImageFit::Stretch},
    {"contain", ImageFit::Contain},
    {"cover", ImageFit::Cover},
    {"tile", ImageFit::Tile},
}};

std::optional<NodeKind> ParseNodeKind(std::string_view name)
{
    if (core::EqualsIgnoreCaseAscii(name, "markdown"))
    {
        return NodeKind::Markdown;
    }
    return LookupEnum(kNodeKinds, name);
}

bool ReadFiniteFloat(const toml::table& tbl, std::string_view key, float& out, float min_val,
                     std::string& err)
{
    if (!tbl.contains(key))
    {
        return true;
    }
    const auto val = tbl[key].value<double>();
    if (!val || !std::isfinite(*val) || static_cast<float>(*val) < min_val)
    {
        err = "Invalid numeric field '" + std::string(key) + "'";
        return false;
    }
    out = static_cast<float>(*val);
    return true;
}

bool ReadNonNegFloat(const toml::node& node, float& out) noexcept
{
    const auto val = node.value<double>();
    if (!val || !std::isfinite(*val) || *val < 0.0)
    {
        return false;
    }
    out = static_cast<float>(*val);
    return true;
}

bool ParsePaddingArray(const toml::array& arr, Insets& out, std::string& err)
{
    if (arr.size() == kPadArrayXY)
    {
        float x = 0.0F;
        float y = 0.0F;
        if (!ReadNonNegFloat(arr[0], x) || !ReadNonNegFloat(arr[1], y))
        {
            err = "Invalid 2-element padding array";
            return false;
        }
        out = Insets::XY(x, y);
        return true;
    }
    if (arr.size() == kPadArrayLTRB)
    {
        float l = 0.0F;
        float t = 0.0F;
        float r = 0.0F;
        float b = 0.0F;
        constexpr std::size_t kIdxBottom = 3U;
        if (!ReadNonNegFloat(arr[0], l) || !ReadNonNegFloat(arr[1], t) ||
            !ReadNonNegFloat(arr[2], r) || !ReadNonNegFloat(arr[kIdxBottom], b))
        {
            err = "Invalid 4-element padding array";
            return false;
        }
        out = {l, t, r, b};
        return true;
    }
    err = "Padding array must have 2 or 4 numbers";
    return false;
}

bool ParsePadding(const toml::node& node, Insets& out, std::string& err)
{
    float scalar = 0.0F;
    if (ReadNonNegFloat(node, scalar))
    {
        out = Insets::All(scalar);
        return true;
    }
    if (const auto* arr = node.as_array())
    {
        return ParsePaddingArray(*arr, out, err);
    }
    err = "Padding must be a valid non-negative number or array";
    return false;
}

bool ParseStyleAlignField(const toml::table& tbl, std::string_view key, Align& out,
                          std::string& err)
{
    const auto val = tbl[key].value<std::string_view>();
    if (!val)
    {
        return true;
    }
    const auto parsed = LookupEnum(kAlignNames, *val);
    if (!parsed)
    {
        err = "Unknown " + std::string(key) + " value: " + std::string(*val);
        return false;
    }
    out = *parsed;
    return true;
}

bool ParseStyle(const toml::table& tbl, LayoutStyle& style, std::string& err)
{
    struct FloatKey
    {
        std::string_view key;
        float LayoutStyle::* ptr;
        float min_val;
    };

    static constexpr std::array<FloatKey, 11> kFloatKeys = {{
        {"width", &LayoutStyle::width, -1.0F},
        {"height", &LayoutStyle::height, -1.0F},
        {"min_w", &LayoutStyle::min_w, 0.0F},
        {"min_h", &LayoutStyle::min_h, 0.0F},
        {"max_w", &LayoutStyle::max_w, 0.0F},
        {"max_h", &LayoutStyle::max_h, 0.0F},
        {"flex_grow", &LayoutStyle::flex_grow, 0.0F},
        {"flex_shrink", &LayoutStyle::flex_shrink, 0.0F},
        {"aspect_ratio", &LayoutStyle::aspect_ratio, 0.0F},
        {"gap", &LayoutStyle::gap, 0.0F},
        {"scroll_y", &LayoutStyle::scroll_y, 0.0F},
    }};
    for (const FloatKey& fk : kFloatKeys)
    {
        if (!ReadFiniteFloat(tbl, fk.key, style.*(fk.ptr), fk.min_val, err))
        {
            return false;
        }
    }
    if (const auto* pad_node = tbl.get("padding");
        pad_node != nullptr && !ParsePadding(*pad_node, style.padding, err))
    {
        return false;
    }
    if (!ParseStyleAlignField(tbl, "align", style.align_items, err) ||
        !ParseStyleAlignField(tbl, "justify", style.justify, err))
    {
        return false;
    }
    if (tbl.contains("columns"))
    {
        const auto cols = tbl["columns"].value<std::int64_t>();
        if (!cols || *cols < 1 || *cols > kMaxColumns)
        {
            err = "Invalid grid column count";
            return false;
        }
        style.columns = static_cast<int>(*cols);
    }
    return true;
}

void ReadOptionalString(const toml::table& tbl, std::string_view key, std::string& out)
{
    if (const auto v = tbl[key].value<std::string>())
    {
        out = *v;
    }
}

void ReadOptionalBool(const toml::table& tbl, std::string_view key, bool& out)
{
    if (const auto v = tbl[key].value<bool>())
    {
        out = *v;
    }
}

void ReadNodeStringsAndFlags(const toml::table& tbl, UINode& out)
{
    ReadOptionalString(tbl, "id", out.id);
    ReadOptionalString(tbl, "text", out.text);
    if (out.text.empty() && out.kind == NodeKind::Markdown)
    {
        ReadOptionalString(tbl, "markdown", out.text);
    }
    ReadOptionalString(tbl, "subtitle", out.subtitle);
    ReadOptionalString(tbl, "sprite", out.sprite_name);
    ReadOptionalString(tbl, "action", out.action_id);
    ReadOptionalString(tbl, "visible_when", out.visible_when);
    ReadOptionalString(tbl, "enabled_when", out.enabled_when);
    ReadOptionalBool(tbl, "bold", out.bold);
    ReadOptionalBool(tbl, "focused", out.focused);
    ReadOptionalBool(tbl, "disabled", out.disabled);
    ReadOptionalBool(tbl, "visible", out.visible);
    ReadOptionalBool(tbl, "elevated", out.elevated);
    ReadOptionalBool(tbl, "indeterminate", out.indeterminate);
    if (const auto v = tbl["active_tab"].value<std::int64_t>())
    {
        out.active_tab = static_cast<int>(*v);
    }
}

bool ReadNodeEnumsAndTabs(const toml::table& tbl, UINode& out, std::string& err)
{
    if (const auto v = tbl["tone"].value<std::string_view>())
    {
        const auto tone = LookupEnum(kToneNames, *v);
        if (!tone)
        {
            err = "Unknown tone: " + std::string(*v);
            return false;
        }
        out.tone = *tone;
    }
    if (const auto v = tbl["image_fit"].value<std::string_view>())
    {
        const auto fit = LookupEnum(kImageFitNames, *v);
        if (!fit)
        {
            err = "Unknown image_fit: " + std::string(*v);
            return false;
        }
        out.image_fit = *fit;
    }
    if (const auto* tabs = tbl["tabs"].as_array())
    {
        for (const auto& entry : *tabs)
        {
            const auto label = entry.value<std::string>();
            if (!label)
            {
                err = "Tab labels must be strings";
                return false;
            }
            out.tabs.push_back(*label);
        }
    }
    return true;
}

bool ParseNode(const toml::table& tbl, UINode& out, int depth, std::string& err);

bool ReadNodeChildren(const toml::table& tbl, UINode& out, int depth, std::string& err)
{
    if (!tbl.contains("children"))
    {
        return true;
    }
    const auto* children = tbl["children"].as_array();
    if (children == nullptr)
    {
        err = "Node 'children' must be an array of tables";
        return false;
    }
    out.children.reserve(children->size());
    for (const auto& child_node : *children)
    {
        const auto* child_tbl = child_node.as_table();
        if (child_tbl == nullptr)
        {
            err = "Each child entry must be a table";
            return false;
        }
        UINode child{};
        if (!ParseNode(*child_tbl, child, depth + 1, err))
        {
            return false;
        }
        out.children.push_back(std::move(child));
    }
    return true;
}

bool ParseNode(const toml::table& tbl, UINode& out, int depth, std::string& err)
{
    if (depth > kMaxDocumentDepth)
    {
        err = "UI document exceeds maximum nesting depth";
        return false;
    }
    const auto kind_str = tbl["kind"].value<std::string_view>();
    if (!kind_str)
    {
        err = "Node is missing required string field 'kind'";
        return false;
    }
    const auto kind = ParseNodeKind(*kind_str);
    if (!kind)
    {
        err = "Unknown node kind: " + std::string(*kind_str);
        return false;
    }
    out = UINode{};
    out.kind = *kind;
    ReadNodeStringsAndFlags(tbl, out);
    if (!ReadNodeEnumsAndTabs(tbl, out, err) ||
        !ReadFiniteFloat(tbl, "value", out.value, kMinNodeValue, err) ||
        !ReadFiniteFloat(tbl, "font_px", out.font_px, 0.0F, err))
    {
        return false;
    }
    if (tbl.contains("style"))
    {
        const auto* style_tbl = tbl["style"].as_table();
        if (style_tbl == nullptr || !ParseStyle(*style_tbl, out.style, err))
        {
            err = err.empty() ? "Node 'style' must be a table" : err;
            return false;
        }
    }
    return ReadNodeChildren(tbl, out, depth, err);
}

} // namespace

UIDocumentResult LoadUIDocumentTOML(std::string_view toml_text)
{
    UIDocumentResult result{};
    const auto parsed = toml::parse(toml_text);
    if (!parsed)
    {
        result.error = std::string(parsed.error().description());
        return result;
    }
    const toml::table& root_tbl = parsed.table();
    const auto schema = root_tbl["schema"].value<std::int64_t>();
    if (!schema || *schema != 1)
    {
        result.error = "Unsupported or missing UI document schema (expected schema = 1)";
        return result;
    }
    const auto* node_tbl = root_tbl["root"].as_table();
    if (node_tbl == nullptr)
    {
        result.error = "UI document is missing required [root] table";
        return result;
    }
    UIDocument doc{};
    doc.schema = 1;
    ReadOptionalString(root_tbl, "id", doc.id);
    ReadOptionalString(root_tbl, "title", doc.title);
    if (!ParseNode(*node_tbl, doc.root, 0, result.error))
    {
        return result;
    }
    result.document = std::move(doc);
    return result;
}

UIDocumentResult LoadUIDocumentFile(const std::filesystem::path& path)
{
    UIDocumentResult result{};
    const auto bytes = core::ReadFileBytes(path);
    if (!bytes.has_value())
    {
        result.error = "Could not read UI document file: " + path.string();
        return result;
    }
    const std::string_view text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    return LoadUIDocumentTOML(text);
}

} // namespace ui
