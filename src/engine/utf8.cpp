#include "engine/utf8.h"

#include <SDL3/SDL_stdinc.h>

#include <cstddef>
#include <string_view>

namespace engine::ui
{

char32_t NextUtf8Codepoint(std::string_view text, std::size_t& pos) noexcept
{
    if (pos >= text.size())
    {
        return U'\0';
    }
    const char* current = text.data() + pos;
    std::size_t remaining = text.size() - pos;
    const auto cp = static_cast<char32_t>(SDL_StepUTF8(&current, &remaining));
    if (cp == U'\0')
    {
        ++pos;
        return cp;
    }
    pos = text.size() - remaining;
    return cp;
}

void RemoveLastUtf8Codepoint(std::string_view& text) noexcept
{
    if (text.empty())
    {
        return;
    }
    const char* const start = text.data();
    const char* end = start + text.size();
    (void)SDL_StepBackUTF8(start, &end);
    text.remove_suffix(static_cast<std::size_t>(start + text.size() - end));
}

} // namespace engine::ui
