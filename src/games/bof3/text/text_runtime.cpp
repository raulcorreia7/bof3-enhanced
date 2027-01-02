#include "games/bof3/text/text_runtime.h"

#include "compat/psx/bus/address_space.h"
#include "games/bof3/emi.h"
#include "games/bof3/text/text_codec.h"
#include "games/bof3/text/text_inventory.h"
#include "games/bof3/text/text_layout.h"
#include "games/bof3/text/text_provider.h"
#include "games/bof3/text_presentation.h"
#include "sdk/runtime/text_output.h"

#include <algorithm>
#include <array>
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
int Group(const DiscTextTable& table)
{
    if (table.form == TextForm::Dialogue)
    {
        return 0;
    }
    if (table.form == TextForm::Resource)
    {
        return table.id.back() - '0';
    }
    constexpr std::array<std::string_view, 6> kNames{".items", ".vital-items", ".weapons",
                                                     ".armor", ".accessories", ".characters"};
    for (std::size_t i = 0U; i < kNames.size(); ++i)
    {
        if (table.id.ends_with(kNames[i]))
        {
            return static_cast<int>(i);
        }
    }
    return -1;
}

int Family(TextForm form)
{
    if (form == TextForm::Dialogue)
    {
        return HOOK_TEXT_DIALOGUE;
    }
    return form == TextForm::Resource ? HOOK_TEXT_SHARED : HOOK_TEXT_FIXED;
}

void LoadTableSlots(const DiscTextTable& table, const EmiTocEntry& row,
                    std::span<const std::uint8_t> archive, const runtime::TextOutput& output,
                    auto& messages)
{
    for (std::size_t slot = 0U; slot < table.slots.size(); ++slot)
    {
        auto replacement = TextReplacement::Prepare(table, slot, archive, output);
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
        auto& message = messages[address];
        message.family = Family(table.form);
        message.group = Group(table);
        const auto bytes = archive.subspan(source.offset, source.length);
        message.original.assign(bytes.begin(), bytes.end());
        auto [it, inserted] = message.translations.emplace(slot, std::move(*replacement));
        if (inserted && slot == source.first_slot)
        {
            message.selected = &it->second;
        }
    }
}
} // namespace

void TextRuntime::Clear() noexcept
{
    m_messages.clear();
    m_find_cache = {};
    m_active_family = static_cast<int>(TextFamily::Unknown);
}

void TextRuntime::Forget(std::uint32_t address, std::size_t size)
{
    m_find_cache = {};
    m_active_family = static_cast<int>(TextFamily::Unknown);
    std::erase_if(m_messages,
                  [address, size](const auto& pair)
                  {
                      const auto start = pair.first;
                      return start < address ? address - start < pair.second.original.size()
                                             : start - address < size;
                  });
}

void TextRuntime::Load(std::string_view path, std::span<const std::uint8_t> archive,
                       std::size_t entry)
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
    for (const auto& table : tables)
    {
        if (table.entry == entry)
        {
            LoadTableSlots(table, row, archive, m_output, m_messages);
        }
    }
}

void TextRuntime::Observe(const std::uint8_t* source, TextRequest request)
{
    m_find_cache = {};
    m_active_family = request.family;
    const auto found = m_messages.find(psx::PackableGuestAddress(source));
    if (found == m_messages.end())
    {
        return;
    }
    auto& message = found->second;
    if (message.family != request.family || message.group != request.group || request.slot < 0)
    {
        return;
    }
    const auto slot = message.translations.find(static_cast<std::size_t>(request.slot));
    message.selected = slot == message.translations.end() ? nullptr : &slot->second;
}

const TextCell* TextRuntime::Find(const std::uint8_t* source, int style) const
{
    (void)style;
    if (m_messages.empty() || source == nullptr)
    {
        return nullptr;
    }
    if (m_find_cache.message != nullptr && source >= m_find_cache.host &&
        source < m_find_cache.host + m_find_cache.size)
    {
        const auto offset = static_cast<std::size_t>(source - m_find_cache.host);
        const Message& message = *m_find_cache.message;
        if (!message.selected || source[0] != message.original[offset])
        {
            m_find_cache = {};
            return nullptr;
        }
        if (offset == 0U && source != m_find_cache.last_source &&
            std::memcmp(m_find_cache.host, message.original.data(), m_find_cache.size) != 0)
        {
            m_find_cache = {};
            return nullptr;
        }
        m_find_cache.last_source = source;
        m_active_family = message.family;
        return message.selected->At(offset);
    }
    const auto address = psx::PackableGuestAddress(source);
    const auto end = m_messages.upper_bound(address);
    if (end == m_messages.begin())
    {
        return nullptr;
    }
    const auto& [start, message] = *std::prev(end);
    const auto offset = address - start;
    if (!message.selected || offset >= message.original.size() ||
        !psx::FitsSnapshotRegion(start, message.original.size()))
    {
        return nullptr;
    }
    const auto* bytes = psx::HostPointer(start);
    if (bytes == nullptr || bytes + offset != source ||
        std::memcmp(bytes, message.original.data(), message.original.size()) != 0)
    {
        return nullptr;
    }
    m_find_cache = FindCache{
        .host = bytes,
        .size = message.original.size(),
        .message = &message,
        .last_source = source,
    };
    m_active_family = message.family;
    return message.selected->At(offset);
}

int TextRuntime::Right(int y, int style) const
{
    return m_layout.RightEdge(y, style, m_active_family);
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
