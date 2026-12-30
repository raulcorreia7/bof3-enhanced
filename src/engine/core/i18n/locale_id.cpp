#include "engine/core/i18n/locale_id.h"

#include "engine/core/text/strings.h"

#include <algorithm>
#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace core::i18n
{
namespace
{

bool IsAllAlpha(std::string_view text) noexcept
{
    return !text.empty() && std::ranges::all_of(text, core::string::IsAsciiAlpha);
}

bool IsAllDigits(std::string_view text) noexcept
{
    return !text.empty() && std::ranges::all_of(text, core::string::IsAsciiDigit);
}

std::string TitleAscii(std::string_view text)
{
    std::string out = core::string::LowerAscii(text);
    if (!out.empty())
    {
        out.front() = core::string::ToUpperAsciiChar(out.front());
    }
    return out;
}

void PushUnique(std::vector<LocaleId>& chain, LocaleId item)
{
    if (item.Empty())
    {
        return;
    }
    if (std::ranges::find(chain, item) == chain.end())
    {
        chain.push_back(std::move(item));
    }
}

} // namespace

std::string LocaleId::Canonical() const
{
    std::string out = language;
    if (!script.empty())
    {
        out.push_back('-');
        out.append(script);
    }
    if (!region.empty())
    {
        out.push_back('-');
        out.append(region);
    }
    return out;
}

std::string LocaleId::LowerTag() const
{
    return core::string::LowerAscii(Canonical());
}

std::optional<LocaleId> LocaleId::Parse(std::string_view tag)
{
    const std::string_view trimmed = core::string::TrimAscii(tag);
    if (trimmed.empty())
    {
        return std::nullopt;
    }

    std::vector<std::string_view> parts;
    std::size_t start = 0U;
    while (start <= trimmed.size())
    {
        const std::size_t sep = trimmed.find_first_of("-_", start);
        const std::string_view part = sep == std::string_view::npos
                                          ? trimmed.substr(start)
                                          : trimmed.substr(start, sep - start);
        if (part.empty())
        {
            return std::nullopt;
        }
        parts.push_back(part);
        if (sep == std::string_view::npos)
        {
            break;
        }
        start = sep + 1U;
    }

    if (parts.empty() || parts.size() > 3U)
    {
        return std::nullopt;
    }

    const std::string_view lang = parts[0];
    if ((lang.size() != 2U && lang.size() != 3U) || !IsAllAlpha(lang))
    {
        return std::nullopt;
    }

    LocaleId result;
    result.language = core::string::LowerAscii(lang);

    std::size_t idx = 1U;
    if (idx < parts.size() && parts[idx].size() == 4U && IsAllAlpha(parts[idx]))
    {
        result.script = TitleAscii(parts[idx]);
        ++idx;
    }

    if (idx < parts.size())
    {
        const std::string_view reg = parts[idx];
        const bool is_alpha_region = reg.size() == 2U && IsAllAlpha(reg);
        const bool is_numeric_region = reg.size() == 3U && IsAllDigits(reg);
        if (!is_alpha_region && !is_numeric_region)
        {
            return std::nullopt;
        }
        result.region = core::string::UpperAscii(reg);
        ++idx;
    }

    if (idx != parts.size())
    {
        return std::nullopt;
    }

    return result;
}

std::vector<LocaleId> LocaleId::ParentChain() const
{
    std::vector<LocaleId> chain;
    if (Empty())
    {
        return chain;
    }

    PushUnique(chain, *this);

    if (language == "zh" && (region == "HK" || region == "MO"))
    {
        PushUnique(chain, LocaleId{.language = language, .script = script, .region = "TW"});
        if (!script.empty())
        {
            PushUnique(chain, LocaleId{.language = language, .script = {}, .region = "TW"});
        }
    }

    if (!script.empty() && !region.empty())
    {
        PushUnique(chain, LocaleId{.language = language, .script = script, .region = {}});
    }

    if (!script.empty() || !region.empty())
    {
        PushUnique(chain, LocaleId{.language = language, .script = {}, .region = {}});
    }

    return chain;
}

bool LocaleId::Matches(const LocaleId& candidate) const noexcept
{
    if (Empty() || candidate.Empty())
    {
        return false;
    }
    if (*this == candidate)
    {
        return true;
    }
    if (language != candidate.language)
    {
        return false;
    }
    if (language == "zh" && (region == "HK" || region == "MO") && candidate.region == "TW" &&
        (candidate.script.empty() || candidate.script == script))
    {
        return true;
    }
    if (!candidate.script.empty() && candidate.script != script)
    {
        return false;
    }
    return candidate.region.empty() || candidate.region == region;
}

std::optional<std::size_t> LocaleId::BestMatchIndex(std::span<const LocaleId> available) const
{
    if (Empty() || available.empty())
    {
        return std::nullopt;
    }
    const std::vector<LocaleId> chain = ParentChain();
    for (const LocaleId& target : chain)
    {
        for (std::size_t i = 0U; i < available.size(); ++i)
        {
            if (available[i] == target)
            {
                return i;
            }
        }
    }
    for (std::size_t i = 0U; i < available.size(); ++i)
    {
        if (available[i].language == language &&
            (script.empty() || available[i].script.empty() || available[i].script == script))
        {
            return i;
        }
    }
    return std::nullopt;
}

} // namespace core::i18n
