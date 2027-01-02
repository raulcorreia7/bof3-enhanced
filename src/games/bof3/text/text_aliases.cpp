#include "games/bof3/text/text_aliases.h"

#include <array>
#include <cstddef>
#include <format>
#include <string>
#include <string_view>
#include <vector>

namespace bof3
{
namespace
{

struct SuffixAlias
{
    std::string_view suffix;
    std::string_view alias;
};

constexpr std::array<std::string_view, 6> kGameEmiPrefixes{{
    "game.item.",
    "game.vital_item.",
    "game.weapon.",
    "game.armor.",
    "game.accessory.",
    "game.ability.",
}};

constexpr std::array<SuffixAlias, 9> kFixedAliases{{
    {".items", "game.item"},
    {".vital-items", "game.vital_item"},
    {".weapons", "game.weapon"},
    {".armor", "game.armor"},
    {".accessories", "game.accessory"},
    {".abilities", "game.ability"},
    {".characters", "game.character"},
    {".credits", "game.credits"},
    {".save-title", "game.save_title"},
}};

std::string LowercaseStem(std::string_view path_or_id)
{
    std::string lower;
    lower.reserve(path_or_id.size());
    for (const char ch : path_or_id)
    {
        if (ch >= 'A' && ch <= 'Z')
        {
            lower.push_back(static_cast<char>(ch - 'A' + 'a'));
        }
        else if (ch == '/')
        {
            lower.push_back('.');
        }
        else
        {
            lower.push_back(ch);
        }
    }
    return lower;
}

std::string ArchiveStemFromPath(std::string_view archive_path)
{
    const std::string lower = LowercaseStem(archive_path);
    const auto emi = lower.rfind(".emi");
    const std::string_view base = emi == std::string_view::npos
                                      ? std::string_view(lower)
                                      : std::string_view(lower).substr(0, emi);
    const auto dot = base.rfind('.');
    return std::string(dot == std::string_view::npos ? base : base.substr(dot + 1U));
}

void AppendSharedAliases(std::string_view table_id, std::vector<std::string>& out)
{
    constexpr std::string_view kMarker = ".shared.";
    const auto pos = table_id.rfind(kMarker);
    if (pos == std::string_view::npos)
    {
        return;
    }
    const std::string_view group = table_id.substr(pos + kMarker.size());
    if (group.empty())
    {
        return;
    }
    const std::string stem = ArchiveStemFromTableID(table_id);
    if (!stem.empty())
    {
        out.push_back(std::format("game.shared.{}.{}", stem, group));
    }
    out.push_back(std::format("game.shared.{}", group));
}

} // namespace

std::string ArchiveStemFromTableID(std::string_view table_id)
{
    const auto emi = table_id.find(".emi.");
    if (emi == std::string_view::npos)
    {
        return {};
    }
    const auto before_emi = table_id.substr(0, emi);
    const auto dot = before_emi.rfind('.');
    return std::string(dot == std::string_view::npos ? before_emi : before_emi.substr(dot + 1U));
}

std::vector<std::string> SemanticTableAliases(std::string_view table_id)
{
    std::vector<std::string> out;
    for (const auto& [suffix, alias] : kFixedAliases)
    {
        if (table_id.ends_with(suffix))
        {
            out.emplace_back(alias);
            return out;
        }
    }
    const std::string stem = ArchiveStemFromTableID(table_id);
    if (table_id.ends_with(".dialogue"))
    {
        if (!stem.empty())
        {
            out.push_back(std::format("game.dialogue.{}", stem));
        }
        return out;
    }
    if (table_id.ends_with(".enemies"))
    {
        if (!stem.empty())
        {
            out.push_back(std::format("game.enemy.{}", stem));
        }
        out.emplace_back("game.enemy");
        return out;
    }
    AppendSharedAliases(table_id, out);
    return out;
}

std::vector<std::string> ArchiveSemanticPrefixes(std::string_view archive_path)
{
    const std::string upper_or_lower = LowercaseStem(archive_path);
    const std::string stem = ArchiveStemFromPath(archive_path);
    std::vector<std::string> out;
    if (upper_or_lower.ends_with("game.emi"))
    {
        return {kGameEmiPrefixes.begin(), kGameEmiPrefixes.end()};
    }
    constexpr std::size_t kMaxArchivePrefixes = 7U;
    out.reserve(kMaxArchivePrefixes);
    if (upper_or_lower.ends_with("status.emi") || upper_or_lower.ends_with("start.emi"))
    {
        out.emplace_back("game.character.");
    }
    if (upper_or_lower.ends_with("shop.emi"))
    {
        out.emplace_back("game.save_title.");
    }
    if (upper_or_lower.ends_with("scena17.emi"))
    {
        out.emplace_back("game.credits.");
    }
    if (!stem.empty())
    {
        out.push_back(std::format("game.dialogue.{}.", stem));
        out.push_back(std::format("game.shared.{}.", stem));
        out.push_back(std::format("game.enemy.{}.", stem));
    }
    out.emplace_back("game.shared.");
    out.emplace_back("game.enemy.");
    return out;
}

} // namespace bof3
