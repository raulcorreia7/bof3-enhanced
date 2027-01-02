#include "game/text/text_codec.h"

#include "game/text/text_formats.h"

#include "engine/core/math/endian.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace bof3
{
namespace
{
struct GlyphMark
{
    std::uint16_t code;
    std::string_view text;
};

struct Command
{
    std::string_view tag;
    bool operand = false;
};

constexpr std::array<Command, 23> kCommands{
    {{"END"},           {"NEWLINE"},   {"PAGE"},        {"GOTO"},         {"INSERT", true},
     {"COLOR", true},   {"NOCOLOR"},   {"VAR", true},   {"LINK", true},   {"NOP09"},
     {"SE", true},      {"GAP"},       {"BOX", true},   {"NOP0D"},        {"NOP0E"},
     {"STYLE0F", true}, {"STYLE10"},   {"WAIT"},        {"SKIP12", true}, {"SKIP13", true},
     {"CHOICE", true},  {"NUM", true}, {"BOXEND", true}}};
constexpr auto kMarks = []
{
    std::array<std::string_view, 256> marks{};
    constexpr std::array<GlyphMark, 12> kPunctuation{{{0x3a, "("},
                                                      {0x3b, ")"},
                                                      {0x3c, ","},
                                                      {0x3d, "-"},
                                                      {0x3e, "."},
                                                      {0x5c, "?"},
                                                      {0x5d, "!"},
                                                      {0x8b, "+"},
                                                      {0x8d, "，"},
                                                      {0x8e, "'"},
                                                      {0x8f, "："},
                                                      {0xff, " "}}};
    for (const auto& [code, mark] : kPunctuation)
    {
        marks[code] = mark;
    }
    return marks;
}();

Command Lookup(TextForm form, std::uint8_t code)
{
    if (form == TextForm::Credits)
    {
        switch (code)
        {
        case 0:
            return {"END"};
        case '\t':
            return {"TAB"};
        case '\n':
            return {"NEWLINE"};
        case '\r':
            return {"CR"};
        default:
            return {};
        }
    }
    if (code < kCommands.size())
    {
        const auto command = kCommands[code];
        if (form != TextForm::Name || code == 0 || (command.operand && command.tag != "STYLE0F"))
        {
            return command;
        }
    }
    constexpr std::uint8_t kBackspace = 0x90;
    if (form != TextForm::Name && code == kBackspace)
    {
        return {"BACKSPACE"};
    }
    return {};
}

void AppendGlyph(std::string& out, TextForm form, std::uint8_t code)
{
    const bool ascii = form == TextForm::Credits;
    const bool letter = (code >= 'A' && code <= 'Z') || (code >= 'a' && code <= 'z') ||
                        (code >= '0' && code <= '9');
    if (letter || (ascii && code >= ' ' && code <= '~' && code != '{' && code != '}'))
    {
        out += static_cast<char>(code);
    }
    else if (!ascii && !kMarks[code].empty())
    {
        out += kMarks[code];
    }
    else
    {
        out += std::format("{{RAW:{:02x}}}", code);
    }
}

bool AppendTitleGlyph(std::string& out, std::uint16_t code)
{
    constexpr std::array<GlyphMark, 5> kTitleMarks{
        {{0x2573, "{ARG}"}, {0x8140, " "}, {0x8144, "."}, {0x8169, "("}, {0x816a, ")"}}};
    for (const auto& [value, mark] : kTitleMarks)
    {
        if (code == value)
        {
            out += mark;
            return true;
        }
    }

    struct Range
    {
        std::uint16_t first;
        std::uint16_t last;
        char base;
    };

    constexpr std::array<Range, 3> kRanges{
        {{0x824f, 0x8258, '0'}, {0x8260, 0x8279, 'A'}, {0x8281, 0x829a, 'a'}}};
    for (const auto& [first, last, base] : kRanges)
    {
        if (code >= first && code <= last)
        {
            out += static_cast<char>(base + code - first);
            return true;
        }
    }
    return false;
}

std::optional<std::string> DecodeTitle(std::span<const std::uint8_t> bytes)
{
    std::string out;
    while (bytes.size() >= 2)
    {
        if (!AppendTitleGlyph(out, core::endian::ReadInt<std::uint16_t, true>(bytes.data())))
        {
            return std::nullopt;
        }
        bytes = bytes.subspan(2);
    }
    if (bytes.size() != 1 || bytes.front() != 0)
    {
        return std::nullopt;
    }
    return out + "{END}";
}

bool IsComplete(TextForm form, std::string_view last, std::size_t length)
{
    if (form == TextForm::Name || last == "END")
    {
        return true;
    }
    return form == TextForm::Dialogue &&
           (last == "BOXEND" || last == "PAGE" || (last == "BOX" && length == 2));
}

std::optional<std::string_view> NextMarker(std::string_view& text)
{
    const auto start = text.find_first_of("{}");
    if (start == std::string_view::npos)
    {
        return std::string_view{};
    }
    const auto end = text.find_first_of("{}", start + 1);
    if (text[start] != '{' || end == std::string_view::npos || text[end] != '}')
    {
        return std::nullopt;
    }
    const auto marker = text.substr(start, end - start + 1);
    text.remove_prefix(end + 1);
    return marker;
}

bool DecodeByte(TextForm form, std::span<const std::uint8_t>& bytes, std::string& out,
                std::string_view& last)
{
    const auto code = bytes.front();
    bytes = bytes.subspan(1);
    const auto [tag, operand] = Lookup(form, code);
    last = tag;
    if (operand)
    {
        if (bytes.empty())
        {
            return false;
        }
        out += std::format("{{{}:{:02x}}}", tag, bytes.front());
        bytes = bytes.subspan(1);
        return true;
    }
    if (!tag.empty())
    {
        out += std::format("{{{}}}", tag);
    }
    else
    {
        AppendGlyph(out, form, code);
    }
    return true;
}

void RecordRunStep(std::vector<TextRun>* runs, bool is_control, std::size_t next_offset)
{
    if (runs == nullptr)
    {
        return;
    }
    if (is_control)
    {
        runs->push_back({next_offset, 0, {}});
    }
    else
    {
        ++runs->back().length;
    }
}

std::optional<std::string> Decode(TextForm form, std::span<const std::uint8_t> bytes,
                                  std::vector<TextRun>* runs)
{
    if (form == TextForm::SaveTitle)
    {
        return DecodeTitle(bytes);
    }
    if (bytes.empty())
    {
        return std::nullopt;
    }
    const auto length = bytes.size();
    std::string out;
    std::string_view last;
    if (runs != nullptr)
    {
        runs->push_back({0, 0, {}});
    }
    while (!bytes.empty())
    {
        const auto start = out.size();
        if (!DecodeByte(form, bytes, out, last))
        {
            return std::nullopt;
        }
        RecordRunStep(runs, out[start] == '{', length - bytes.size());
    }
    if (!IsComplete(form, last, length))
    {
        return std::nullopt;
    }
    return out;
}

}

std::string_view NativeGlyphMark(std::uint8_t code) noexcept
{
    return kMarks[code];
}

std::optional<std::string> DecodeText(TextForm form, std::span<const std::uint8_t> bytes)
{
    return Decode(form, bytes, nullptr);
}

namespace
{
// Bare names in locale packs omit the fixed field's trailing terminators.
std::string_view NameWithoutPadding(std::string_view original)
{
    const auto first = original.find('{');
    if (first == original.npos)
    {
        return original;
    }
    auto tail = original.substr(first);
    while (tail.starts_with("{END}"))
    {
        tail.remove_prefix(std::string_view{"{END}"}.size());
    }
    return tail.empty() ? original.substr(0, first) : original;
}

bool ApplyTranslation(TextForm form, std::string_view original, std::string_view translation,
                      std::span<TextRun> runs)
{
    if (form == TextForm::Name)
    {
        if (translation.find_first_of("{}") == translation.npos)
        {
            original = NameWithoutPadding(original);
        }
        if (original == translation)
        {
            return false;
        }
    }
    if (!SameTextControls(original, translation) || !SamePrintfSpecifiers(original, translation))
    {
        return false;
    }
    for (auto& run : runs)
    {
        run.text = translation.substr(0, translation.find('{'));
        if (run.length == 0 && !run.text.empty())
        {
            return false;
        }
        translation.remove_prefix(run.text.size());
        if (!translation.empty())
        {
            translation.remove_prefix(translation.find('}') + 1);
        }
    }
    return true;
}
}

std::optional<std::vector<TextRun>>
TranslateRuns(TextForm form, std::span<const std::uint8_t> bytes, std::string_view translation)
{
    if (form == TextForm::SaveTitle || translation.empty())
    {
        return std::nullopt;
    }
    std::vector<TextRun> runs;
    const auto decoded = Decode(form, bytes, &runs);
    if (!decoded)
    {
        return std::nullopt;
    }
    if (!ApplyTranslation(form, *decoded, translation, runs))
    {
        return std::nullopt;
    }
    return runs;
}

bool SameTextControls(std::string_view original, std::string_view translated)
{
    while (true)
    {
        const auto expected = NextMarker(original);
        if (!expected || expected != NextMarker(translated))
        {
            return false;
        }
        if (expected->empty())
        {
            return true;
        }
    }
}

bool HasBalancedControls(std::string_view text)
{
    while (true)
    {
        const auto marker = NextMarker(text);
        if (!marker)
        {
            return false;
        }
        if (marker->empty())
        {
            return true;
        }
    }
}

std::string FormatControlMarkers(std::string_view text)
{
    std::string out;
    while (true)
    {
        const auto marker = NextMarker(text);
        if (!marker || marker->empty())
        {
            break;
        }
        if (!out.empty())
        {
            out += ' ';
        }
        out += *marker;
    }
    return out;
}
}
