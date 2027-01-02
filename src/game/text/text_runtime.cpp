#include "game/text/text_runtime.h"

#include "game/emi.h"
#include "game/text/text_codec.h"
#include "game/text/text_inventory.h"
#include "game/text/text_layout.h"
#include "game/text/text_provider.h"
#include "game/text_presentation.h"

#include "psx/bus/address_space.h"
#include "sdk/runtime/text_output.h"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <hooks/mods.h>
#include <iterator>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace bof3
{

static_assert(static_cast<int>(TextStyle::Normal) == HOOK_TEXT_NORMAL);
static_assert(static_cast<int>(TextStyle::Number) == HOOK_TEXT_NUMBER);
static_assert(static_cast<int>(TextStyle::Small) == HOOK_TEXT_SMALL);
static_assert(static_cast<int>(TextStyle::SmallAlt) == HOOK_TEXT_SMALL_ALT);
static_assert(static_cast<int>(TextStyle::Ascii) == HOOK_TEXT_ASCII);
static_assert(static_cast<int>(TextStyle::Glyph) == HOOK_TEXT_GLYPH);
static_assert(static_cast<int>(TextStyle::Animated) == HOOK_TEXT_ANIMATED);
static_assert(static_cast<int>(TextFamily::Dialogue) == HOOK_TEXT_DIALOGUE);
static_assert(static_cast<int>(TextFamily::Shared) == HOOK_TEXT_SHARED);
static_assert(static_cast<int>(TextFamily::Link) == HOOK_TEXT_LINK);
static_assert(static_cast<int>(TextFamily::Fixed) == HOOK_TEXT_FIXED);

namespace
{
TextNameRows NameRows(const DiscTextTable& table, TextNameSource names)
{
    if (!names || table.form != TextForm::Name)
    {
        return {};
    }
    const auto id = std::string_view(table.id);
    const auto split = id.rfind('.');
    return split == id.npos ? TextNameRows{} : names(id.substr(split + 1U));
}

std::pair<int, int> TextSelector(const DiscTextTable& table, int group)
{
    if (table.form == TextForm::Dialogue)
    {
        return {HOOK_TEXT_DIALOGUE, 0};
    }
    if (table.form == TextForm::Resource)
    {
        return {HOOK_TEXT_SHARED, table.id.back() - '0'};
    }
    return {HOOK_TEXT_FIXED, group};
}
} // namespace

void TextRuntime::LoadTable(const DiscTextTable& table, const EmiTocEntry& row,
                            std::span<const std::uint8_t> archive, TextNameSource names)
{
    const auto rows = NameRows(table, names);
    const auto [family, group] = TextSelector(table, rows.group);
    for (std::size_t slot = 0U; slot < table.slots.size(); ++slot)
    {
        auto replacement = TextReplacement::Prepare(table, slot, archive, m_output);
        if (!replacement)
        {
            continue;
        }
        const auto& source = table.slots[slot];
        const auto offset = source.offset - row.data_offset;
        if (offset >= row.size || source.length > row.size - offset ||
            !std::in_range<std::uint32_t>(offset + static_cast<std::uint64_t>(row.load_arg)))
        {
            continue;
        }
        const auto address = row.load_arg + static_cast<std::uint32_t>(offset);
        auto& message = m_messages[address];
        message.family = family;
        message.group = group;
        if (rows.base && slot < rows.count && source.length <= rows.width &&
            rows.width <= rows.stride)
        {
            message.native = reinterpret_cast<std::uintptr_t>(rows.base) + slot * rows.stride;
        }
        const auto bytes = archive.subspan(source.offset, source.length);
        message.original.assign(bytes.begin(), bytes.end());
        auto [it, inserted] = message.translations.emplace(slot, std::move(*replacement));
        if (inserted && slot == source.first_slot)
        {
            message.selected = &it->second;
        }
    }
}

void TextRuntime::Clear() noexcept
{
    m_current = {};
    m_sources.clear();
    m_messages.clear();
    m_active_family = static_cast<int>(TextFamily::Unknown);
}

void TextRuntime::Forget(std::uint32_t address, std::size_t size)
{
    m_current = {};
    m_active_family = static_cast<int>(TextFamily::Unknown);
    const auto removed =
        std::erase_if(m_messages,
                      [address, size](const auto& pair)
                      {
                          const auto start = pair.first;
                          return start < address ? address - start < pair.second.original.size()
                                                 : start - address < size;
                      });
    if (removed != 0U)
    {
        IndexSources();
    }
}

void TextRuntime::Load(std::string_view path, std::span<const std::uint8_t> archive,
                       std::size_t entry, TextNameSource names)
{
    std::vector<EmiTocEntry> toc;
    if (!ParseEmiToc(archive, toc) || entry >= toc.size())
    {
        return;
    }
    const auto& row = toc[entry];
    Forget(row.load_arg, row.size);
    std::vector<DiscTextTable> tables;
    if (!ReadTextArchive(path, archive, tables, m_serial))
    {
        return;
    }
    const auto count = m_messages.size();
    for (const auto& table : tables)
    {
        if (table.entry == entry)
        {
            LoadTable(table, row, archive, names);
        }
    }
    if (m_messages.size() != count)
    {
        IndexSources();
    }
}

void TextRuntime::IndexSources()
{
    // One translation owns both addresses. Save-state addresses use a different memory layout.
    m_sources.clear();
    for (auto& [address, message] : m_messages)
    {
        if (message.native != 0U)
        {
            m_sources.push_back({message.native, &message});
        }
        const auto size = message.original.size();
        if (size == 0U ||
            !(psx::FitsSnapshotRegion(address, size) ||
              (psx::InRam(address) && size <= psx::kRamSize - (address - psx::kRamBase))))
        {
            continue;
        }
        const auto base = reinterpret_cast<std::uintptr_t>(psx::HostPointer(address));
        const auto last = address + static_cast<std::uint32_t>(size - 1U);
        if (base != 0U &&
            reinterpret_cast<std::uintptr_t>(psx::HostPointer(last)) == base + size - 1U)
        {
            m_sources.push_back({base, &message});
        }
    }
    std::ranges::sort(m_sources, {}, &Source::base);
}

TextRuntime::Source TextRuntime::Locate(const std::uint8_t* text) const
{
    const auto address = reinterpret_cast<std::uintptr_t>(text);
    if (m_current.message && address - m_current.base < m_current.message->original.size())
    {
        return m_current;
    }
    const auto end = std::ranges::upper_bound(m_sources, address, {}, &Source::base);
    if (end == m_sources.begin())
    {
        return {};
    }
    const auto& row = *std::prev(end);
    if (address - row.base >= row.message->original.size())
    {
        return {};
    }
    return row;
}

void TextRuntime::Observe(const std::uint8_t* source, TextRequest request)
{
    m_current = {};
    m_active_family = request.family;
    const auto row = Locate(source);
    if (!row.message || row.base != reinterpret_cast<std::uintptr_t>(source))
    {
        return;
    }
    auto& message = *row.message;
    if (message.family != request.family || message.group != request.group || request.slot < 0)
    {
        return;
    }
    const auto slot = message.translations.find(static_cast<std::size_t>(request.slot));
    message.selected = slot == message.translations.end() ? nullptr : &slot->second;
}

bool TextRuntime::Message::Matches(std::uintptr_t base, std::size_t offset, bool continuing) const
{
    const auto* bytes = reinterpret_cast<const std::uint8_t*>(base);
    if (original.size() == kGameNameBytes)
    {
        // The native ability and vital item tables are volatile. Check the complete field
        // even on a continuation so a renamed row cannot inherit its old translation.
        if (native == base)
        {
            const auto* row = reinterpret_cast<const volatile std::uint8_t*>(base);
            return std::equal(row, row + kGameNameBytes, original.data());
        }
        return std::memcmp(bytes, original.data(), kGameNameBytes) == 0;
    }
    if (native == 0U && continuing && offset != 0U)
    {
        return bytes[offset] == original[offset];
    }
    return std::memcmp(bytes, original.data(), original.size()) == 0;
}

const TextCell* TextRuntime::CellAt(const std::uint8_t* source) const
{
    const auto row = Locate(source);
    if (!row.message || !row.message->selected)
    {
        return nullptr;
    }
    const auto& message = *row.message;
    const auto offset = reinterpret_cast<std::uintptr_t>(source) - row.base;
    if (!message.Matches(row.base, offset, m_current.base == row.base))
    {
        m_current = {};
        return nullptr;
    }
    m_current = row;
    m_active_family = message.family;
    return message.selected->At(offset);
}

int TextRuntime::Right(int y, int style) const
{
    return m_layout.RightEdge(y, style, m_active_family);
}

void TextRuntime::CoverWindow(runtime::TextRect bounds, std::uint8_t flags)
{
    const auto [x, y, width, height] = bounds;
    // UI_WindowDraw trims its two four-pixel side strips independently at each corner.
    constexpr int kEdge = 4;
    constexpr unsigned kTopLeft = 0x80U;
    constexpr unsigned kTopRight = 0x40U;
    constexpr unsigned kBottomLeft = 0x20U;
    constexpr unsigned kBottomRight = 0x10U;
    if ((flags & (kTopLeft | kTopRight | kBottomLeft | kBottomRight)) == 0U)
    {
        m_output.CoverEarlierText(bounds);
        return;
    }
    for (int line = 0; line < height;)
    {
        if (line == kEdge && height > 2 * kEdge)
        {
            m_output.CoverEarlierText({x, y + line, width, height - 2 * kEdge});
            line = height - kEdge;
            continue;
        }
        const auto inset = [&](unsigned top, unsigned bottom)
        {
            return std::max({0, (flags & top) ? kEdge - line : 0,
                             (flags & bottom) ? kEdge - (height - line - 1) : 0});
        };
        const int left = inset(kTopLeft, kBottomLeft);
        const int right = inset(kTopRight, kBottomRight);
        if (width > left + right)
        {
            m_output.CoverEarlierText({x + left, y + line, width - left - right, 1});
        }
        ++line;
    }
}

namespace
{
bool FitsFramePage(int origin, int extent, bool repeat)
{
    constexpr int kCell = TextFramePage::kCell;
    return origin >= 0 && origin % kCell == 0 && extent > 0 && extent % kCell == 0 &&
           origin <= TextFramePage::kExtent - (repeat ? kCell : extent);
}

void CoverTile(const runtime::TextOutputApi& output, const TextFramePage::Tile& tile, int x, int y)
{
    for (auto i = 0UZ; i < tile.size();)
    {
        auto end = i + 1U;
        while (end < tile.size() && tile[end] == tile[i])
        {
            ++end;
        }
        unsigned bits = tile[i];
        while (bits != 0U)
        {
            const auto left = std::countr_zero(bits);
            const auto width = std::countr_one(bits >> left);
            output.CoverEarlierText(
                {x + left, y + static_cast<int>(i), width, static_cast<int>(end - i)});
            bits &= ~((1U << (left + width)) - 1U);
        }
        i = end;
    }
}
} // namespace

void TextRuntime::CoverFrame(TextFrameSprite sprite)
{
    if (!m_frames || !m_output.Occluder())
    {
        return;
    }
    using enum TextFrameSprite::Source;
    const auto [x, y, width, height] = sprite.bounds;
    const auto& page = sprite.source == Panel ? m_frames->panels : m_frames->windows;
    const bool repeat = sprite.source == WindowTile;
    constexpr int kCell = TextFramePage::kCell;
    if (!FitsFramePage(sprite.u, width, repeat) || !FitsFramePage(sprite.v, height, repeat))
    {
        return;
    }
    const auto tile_at = [&](int dx, int dy) -> const TextFramePage::Tile&
    {
        const int row = (sprite.v + dy) / kCell;
        const int col = (sprite.u + dx) / kCell;
        return page.tiles[static_cast<std::size_t>(row * TextFramePage::kColumns + col)];
    };
    // A solid repeating fill is one rectangle regardless of the window size.
    const auto& tile = tile_at(0, 0);
    if (repeat && std::ranges::all_of(tile, [](auto row) { return row == 0xFF; }))
    {
        m_output.CoverEarlierText(sprite.bounds);
        return;
    }
    for (int dy = 0; dy < height; dy += kCell)
    {
        for (int dx = 0; dx < width; dx += kCell)
        {
            CoverTile(m_output, repeat ? tile : tile_at(dx, dy), x + dx, y + dy);
        }
    }
}

bool TextRuntime::DrawGlyph(TextPosition position)
{
    if (!m_output.HasOutline() || position.glyph < 0 || position.glyph > 255)
    {
        return false;
    }
    const auto code = static_cast<std::uint8_t>(position.glyph);
    const bool raw = position.style == HOOK_TEXT_ASCII || position.style == HOOK_TEXT_GLYPH;
    const bool small = position.style == HOOK_TEXT_GLYPH || position.style == HOOK_TEXT_SMALL;
    // The alternate and number sheets contain non-text symbols. Leave those,
    // control bytes and unknown glyphs on the native texture path.
    if (!raw && !small && position.style != HOOK_TEXT_NORMAL &&
        position.style != HOOK_TEXT_ANIMATED)
    {
        return false;
    }
    const bool letter = (code >= 'A' && code <= 'Z') || (code >= 'a' && code <= 'z') ||
                        (code >= '0' && code <= '9');
    char bytes[2]{static_cast<char>(code), 0};
    std::string_view text;
    if (letter || (raw && code > ' ' && code <= '~'))
    {
        text = {bytes, 1};
    }
    else if (raw && code >= 0xA0U)
    {
        bytes[0] = static_cast<char>(0xC0U | (code >> 6U));
        bytes[1] = static_cast<char>(0x80U | (code & 0x3FU));
        text = {bytes, 2};
    }
    else if (!raw && code != 0xFFU)
    {
        text = NativeGlyphMark(code);
    }
    return !text.empty() &&
           m_output.Draw(text, position.x, position.y, 8, small ? 8 : 12, position.palette);
}

bool TextRuntime::Draw(const TextCell& cell, TextPosition position)
{
    constexpr int kSmallGlyphHeight = 8;
    constexpr int kNormalGlyphHeight = 12;
    const bool small = position.style == HOOK_TEXT_SMALL || position.style == HOOK_TEXT_SMALL_ALT ||
                       position.style == HOOK_TEXT_GLYPH;
    return m_output.Draw(cell.text, position.x, position.y, cell.advance,
                         small ? kSmallGlyphHeight : kNormalGlyphHeight, position.palette);
}

} // namespace bof3
