#include "features/mods/v1/manifest.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace modding::v1
{
namespace
{
constexpr std::size_t kMaxList = 32;
constexpr std::size_t kMaxKey = 32;
constexpr std::size_t kMaxText = 64;
constexpr std::size_t kMaxHelp = 256;

bool Text(std::string_view text, std::size_t limit)
{
    constexpr auto kDelete = 0x7f;
    return !text.empty() && text.size() <= limit &&
           std::ranges::none_of(text, [](char c)
                                { return static_cast<unsigned char>(c) < ' ' || c == kDelete; });
}

bool Name(std::string_view text, std::string_view extra, std::size_t limit)
{
    return !text.empty() && text.size() <= limit &&
           std::ranges::all_of(
               text, [extra](char c)
               { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || extra.contains(c); });
}

std::optional<std::vector<std::string>> Strings(const toml::table& table, std::string_view key)
{
    std::vector<std::string> values;
    if (!table.contains(key))
    {
        return values;
    }
    const auto* array = table[key].as_array();
    if (array == nullptr || array->size() > kMaxList)
    {
        return std::nullopt;
    }
    for (const auto& node : *array)
    {
        const auto value = node.value_exact<std::string>();
        if (!value || std::ranges::find(values, *value) != values.end())
        {
            return std::nullopt;
        }
        values.push_back(*value);
    }
    return values;
}

bool ReadDependencies(const toml::table& root, Manifest& manifest)
{
    constexpr std::size_t kMaxId = 128;
    constexpr std::string_view kPrefixes = "?!~";
    constexpr std::array kKinds{DependencyKind::Optional, DependencyKind::Incompatible,
                                DependencyKind::Unordered};
    const auto entries = Strings(root, "dependencies");
    if (!entries)
    {
        return false;
    }
    for (std::string_view entry : *entries)
    {
        Dependency dependency;
        if (entry.size() > 2 && entry[1] == ' ' && kPrefixes.contains(entry[0]))
        {
            dependency.kind = kKinds.at(kPrefixes.find(entry[0]));
            entry.remove_prefix(2);
        }
        if (!Name(entry, "-", kMaxId) ||
            std::ranges::find(manifest.dependencies, entry, &Dependency::id) !=
                manifest.dependencies.end())
        {
            return false;
        }
        dependency.id = entry;
        manifest.dependencies.push_back(std::move(dependency));
    }
    return true;
}

bool ReadInternals(const toml::table& root, Manifest& manifest)
{
    constexpr std::size_t kMaxPath = 128;
    auto paths = Strings(root, "internals");
    if (!paths || (root.contains("internals") && paths->empty()) ||
        !std::ranges::all_of(*paths,
                             [](const std::string& path) { return Name(path, "._", kMaxPath); }))
    {
        return false;
    }
    manifest.internals = std::move(*paths);
    return true;
}

bool ReadCapabilities(const toml::table& root, Manifest& manifest)
{
    constexpr std::array<std::pair<std::string_view, Capability>, 5> kNames{{
        {"party.write", Capability::PartyWrite},
        {"battle.write", Capability::BattleWrite},
        {"wallet.write", Capability::WalletWrite},
        {"inventory.write", Capability::InventoryWrite},
        {"text.read", Capability::TextRead},
    }};
    const auto names = Strings(root, "capabilities");
    if (!names)
    {
        return false;
    }
    const std::span capabilities(kNames);
    for (const auto& name : *names)
    {
        const auto found =
            std::ranges::find(capabilities, name, &std::pair<std::string_view, Capability>::first);
        if (found == capabilities.end())
        {
            return false;
        }
        manifest.capabilities |= static_cast<std::uint8_t>(found->second);
    }
    return true;
}

std::optional<int> Integer(const toml::table& table, std::string_view key)
{
    const auto value = table[key].value_exact<std::int64_t>();
    if (!value || *value < std::numeric_limits<int>::min() ||
        *value > std::numeric_limits<int>::max())
    {
        return std::nullopt;
    }
    return static_cast<int>(*value);
}

bool ReadBool(const toml::table& table, Setting& setting)
{
    const auto initial = table["default"].value_exact<bool>();
    setting.initial = initial.value_or(false) ? 1 : 0;
    return initial.has_value();
}

bool ReadInt(const toml::table& table, Setting& setting)
{
    const auto initial = Integer(table, "default");
    const auto min = Integer(table, "min");
    const auto max = Integer(table, "max");
    const auto step = table.contains("step") ? Integer(table, "step") : std::optional{1};
    if (!initial || !min || !max || !step || *step < 1 || *initial < *min || *initial > *max)
    {
        return false;
    }
    setting.initial = *initial;
    setting.min = *min;
    setting.max = *max;
    setting.step = *step;
    return true;
}

bool ReadChoice(const toml::table& table, Setting& setting)
{
    auto choices = Strings(table, "choices");
    const auto initial = table["default"].value_exact<std::string>();
    if (!choices || choices->empty() || !initial ||
        !std::ranges::all_of(*choices, [](const auto& c) { return Text(c, kMaxText); }))
    {
        return false;
    }
    const auto found = std::ranges::find(*choices, *initial);
    if (found == choices->end())
    {
        return false;
    }
    setting.initial = static_cast<int>(found - choices->begin());
    setting.max = static_cast<int>(choices->size()) - 1;
    setting.choices = std::move(*choices);
    return true;
}

bool ReadSetting(const toml::table& table, Setting& setting)
{
    setting.key = table["key"].value_or(std::string{});
    setting.label = table["label"].value_or(std::string{});
    setting.help = table["help"].value_or(std::string{});
    if (!Name(setting.key, "_", kMaxKey) || !Text(setting.label, kMaxText) ||
        (table.contains("help") && !Text(setting.help, kMaxHelp)))
    {
        return false;
    }
    const auto common = 3U + static_cast<std::size_t>(table.contains("help")) +
                        static_cast<std::size_t>(table.contains("default"));
    const auto type = table["type"].value_or(std::string_view{});
    if (type == "bool")
    {
        setting.type = SettingType::Bool;
        return table.size() == common && ReadBool(table, setting);
    }
    if (type == "int")
    {
        setting.type = SettingType::Int;
        const auto range = 2U + static_cast<std::size_t>(table.contains("step"));
        return table.size() == common + range && ReadInt(table, setting);
    }
    setting.type = SettingType::Choice;
    return type == "choice" && table.size() == common + 1U && ReadChoice(table, setting);
}

bool ReadSettings(const toml::table& root, Manifest& manifest)
{
    if (!root.contains("settings"))
    {
        return true;
    }
    const auto* array = root["settings"].as_array();
    if (array == nullptr || array->size() > kMaxList)
    {
        return false;
    }
    for (const auto& node : *array)
    {
        const auto* table = node.as_table();
        Setting setting;
        if (table == nullptr || !ReadSetting(*table, setting) ||
            std::ranges::find(manifest.settings, setting.key, &Setting::key) !=
                manifest.settings.end())
        {
            return false;
        }
        manifest.settings.push_back(std::move(setting));
    }
    return true;
}

bool OptionalText(const toml::table& root, std::string_view key, std::optional<std::string>& out)
{
    if (!root.contains(key))
    {
        return true;
    }
    out = root[key].value_exact<std::string>();
    return out.has_value();
}

bool KnownKeys(const toml::table& root)
{
    constexpr std::array<std::string_view, 11> kKeys{
        "api_version", "id",           "name",     "description",  "api",   "internals",
        "version",     "dependencies", "settings", "capabilities", "author"};
    return std::ranges::all_of(root, [&](const auto& entry)
                               { return std::ranges::contains(kKeys, entry.first.str()); });
}

std::optional<Manifest> ReadScript(const toml::table& root)
{
    if (!KnownKeys(root))
    {
        return std::nullopt;
    }
    Manifest manifest;
    manifest.api = root["api"].value_exact<std::int64_t>().value_or(0);
    if (manifest.api < 1 || manifest.api > kApiRevision || !ReadInternals(root, manifest) ||
        !OptionalText(root, "version", manifest.version) ||
        !OptionalText(root, "author", manifest.author) || !ReadDependencies(root, manifest) ||
        !ReadCapabilities(root, manifest) || !ReadSettings(root, manifest))
    {
        return std::nullopt;
    }
    return manifest;
}

template <typename Identity> bool ReadIdentity(const toml::table& root, Identity& out)
{
    auto id = root["id"].value_exact<std::string>();
    auto name = root["name"].value_exact<std::string>();
    if (!id || !name || !OptionalText(root, "description", out.description))
    {
        return false;
    }
    out.id = std::move(*id);
    out.name = std::move(*name);
    return true;
}

bool PackShape(const toml::table& root)
{
    constexpr std::size_t kFieldCount = 4;
    const bool asset = root.contains("emblem") || root.contains("font");
    const auto count = kFieldCount + static_cast<std::size_t>(root.contains("description")) +
                       static_cast<std::size_t>(asset);
    return root.size() == count && (!root.contains("emblem") || root.contains("theme")) &&
           (!root.contains("font") || root.contains("localization"));
}

bool BundleShape(const toml::table& root)
{
    constexpr std::size_t kFieldCount = 4;
    const auto count = kFieldCount + static_cast<std::size_t>(root.contains("description"));
    return root.size() == count && root["api_version"].value_exact<std::int64_t>() == 1;
}

std::optional<BundleEntry> ReadBundleEntry(const toml::table* table, std::string_view flag)
{
    if (table == nullptr)
    {
        return std::nullopt;
    }
    BundleEntry entry;
    entry.flagged = table->contains(flag);
    auto id = (*table)["id"].value_exact<std::string>();
    auto name = (*table)["name"].value_exact<std::string>();
    if (table->size() != 2U + static_cast<std::size_t>(entry.flagged) || !id || !name ||
        (entry.flagged && (*table)[flag].value_exact<bool>() != true))
    {
        return std::nullopt;
    }
    entry.id = std::move(*id);
    entry.name = std::move(*name);
    return entry;
}

std::optional<std::string> Violation(const Node& mod, const Dependency& dependency, bool present)
{
    if (dependency.kind == DependencyKind::Incompatible && present)
    {
        return std::format("{} is incompatible with {}", mod.id, dependency.id);
    }
    const bool required =
        dependency.kind == DependencyKind::Required || dependency.kind == DependencyKind::Unordered;
    if (required && !present)
    {
        return std::format("{} requires {}", mod.id, dependency.id);
    }
    return std::nullopt;
}

std::expected<std::vector<std::size_t>, std::string> After(std::span<const Node> mods,
                                                           const Node& mod)
{
    std::vector<std::size_t> after;
    for (const auto& dependency : mod.manifest->dependencies)
    {
        const auto found = std::ranges::find(mods, dependency.id, &Node::id);
        const bool present = found != mods.end();
        if (auto violation = Violation(mod, dependency, present))
        {
            return std::unexpected(std::move(*violation));
        }
        const bool ordered = dependency.kind == DependencyKind::Required ||
                             dependency.kind == DependencyKind::Optional;
        if (present && ordered)
        {
            after.push_back(static_cast<std::size_t>(found - mods.begin()));
        }
    }
    return after;
}

std::size_t NextReady(std::span<const Node> mods, std::span<const std::vector<std::size_t>> after,
                      const std::vector<bool>& placed)
{
    auto next = mods.size();
    for (std::size_t i = 0; i < mods.size(); ++i)
    {
        const bool ready =
            !placed[i] && std::ranges::all_of(after[i], [&](std::size_t d) { return placed[d]; });
        if (ready && (next == mods.size() || mods[i].id < mods[next].id))
        {
            next = i;
        }
    }
    return next;
}

std::optional<PackManifest> ReadPack(const toml::table& root)
{
    PackManifest pack;
    if (root["api_version"].value_exact<std::int64_t>() != 1 || !ReadIdentity(root, pack))
    {
        return std::nullopt;
    }
    if (root.contains("api"))
    {
        pack.script = ReadScript(root);
        return pack.script ? std::optional{std::move(pack)} : std::nullopt;
    }
    const bool payload =
        OptionalText(root, "theme", pack.theme) && OptionalText(root, "profile", pack.profile) &&
        OptionalText(root, "localization", pack.localization) &&
        OptionalText(root, "emblem", pack.emblem) && OptionalText(root, "font", pack.font);
    return payload && PackShape(root) ? std::optional{std::move(pack)} : std::nullopt;
}

std::optional<BundleManifest> ReadBundle(const toml::table& root)
{
    BundleManifest bundle;
    const bool themes = root.contains("themes");
    if (themes == root.contains("languages") || !BundleShape(root) || !ReadIdentity(root, bundle))
    {
        return std::nullopt;
    }
    bundle.kind = themes ? BundleKind::Themes : BundleKind::Languages;
    const auto* entries = root[themes ? "themes" : "languages"].as_array();
    if (entries == nullptr)
    {
        return std::nullopt;
    }
    const std::string_view flag = themes ? "emblem" : "font";
    for (const auto& node : *entries)
    {
        auto entry = ReadBundleEntry(node.as_table(), flag);
        if (!entry)
        {
            return std::nullopt;
        }
        bundle.entries.push_back(std::move(*entry));
    }
    return bundle;
}

} // namespace

std::optional<std::variant<PackManifest, BundleManifest>>
ParseCatalogManifest(std::string_view text)
{
    const auto parsed = toml::parse(text);
    if (!parsed)
    {
        return std::nullopt;
    }
    const auto& root = parsed.table();
    if (root.contains("themes") || root.contains("languages"))
    {
        auto bundle = ReadBundle(root);
        return bundle
                   ? std::optional<std::variant<PackManifest, BundleManifest>>{std::move(*bundle)}
                   : std::nullopt;
    }
    auto pack = ReadPack(root);
    return pack ? std::optional<std::variant<PackManifest, BundleManifest>>{std::move(*pack)}
                : std::nullopt;
}

std::expected<std::vector<std::size_t>, std::string> LoadOrder(std::span<const Node> mods)
{
    std::vector<std::vector<std::size_t>> after;
    for (const auto& mod : mods)
    {
        auto edges = After(mods, mod);
        if (!edges)
        {
            return std::unexpected(std::move(edges.error()));
        }
        after.push_back(std::move(*edges));
    }
    std::vector<std::size_t> order;
    std::vector<bool> placed(mods.size());
    while (order.size() < mods.size())
    {
        const auto next = NextReady(mods, after, placed);
        if (next == mods.size())
        {
            return std::unexpected(std::string("Mod dependencies form a cycle"));
        }
        placed[next] = true;
        order.push_back(next);
    }
    return order;
}
} // namespace modding::v1
