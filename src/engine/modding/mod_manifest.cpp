#include "engine/core/memory/string_map.h"
#include "engine/modding/script/manifest.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <limits>
#include <optional>
#include <queue>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace modding
{
namespace
{
constexpr std::size_t kMaxList = 1024;
constexpr std::size_t kMaxSettings = 2048;
constexpr std::size_t kMaxKey = 64;
constexpr std::size_t kMaxText = 1024;
constexpr std::size_t kMaxHelp = 4096;
constexpr std::size_t kMaxSection = 64;
constexpr int kMinSettingOrder = -100000;
constexpr int kMaxSettingOrder = 100000;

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

bool ValidPlacement(std::string_view text)
{
    constexpr std::array<std::string_view, 4> kPrefixes = {
        "page:", "tab:", "group:", "menu_group:"};
    for (const std::string_view prefix : kPrefixes)
    {
        if (text.starts_with(prefix))
        {
            text.remove_prefix(prefix.size());
            break;
        }
    }
    return Name(text, "._-", kMaxKey);
}

bool ReadPlacement(const toml::table& table, Setting& setting)
{
    const bool has_placement = table.contains("placement");
    const bool has_alias = table.contains("menu_group");
    if (has_placement && has_alias)
    {
        return false;
    }
    if (!has_placement && !has_alias)
    {
        return true;
    }
    const std::string_view key = has_placement ? "placement" : "menu_group";
    const auto value = table[key].value_exact<std::string>();
    if (!value || (has_placement ? !ValidPlacement(*value) : !Name(*value, "._-", kMaxKey)))
    {
        return false;
    }
    setting.placement = has_placement ? *value : ("menu_group:" + *value);
    return true;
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
    constexpr std::size_t kMaxID = 128;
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
        if (!Name(entry, "-", kMaxID) ||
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
    constexpr std::array<std::pair<std::string_view, Capability>, 17> kNames{{
        {"party.write", Capability::PartyWrite},
        {"battle.write", Capability::BattleWrite},
        {"wallet.write", Capability::WalletWrite},
        {"inventory.write", Capability::InventoryWrite},
        {"text.read", Capability::TextRead},
        {"text.write", Capability::TextWrite},
        {"data.write", Capability::DataWrite},
        {"internals", Capability::Internals},
        {"field.write", Capability::FieldWrite},
        {"audio.write", Capability::AudioWrite},
        {"settings.write", Capability::SettingsWrite},
        {"input.write", Capability::InputWrite},
        {"render.write", Capability::RenderWrite},
        {"dev.write", Capability::DevWrite},
        {"asset.read", Capability::AssetRead},
        {"unrestricted", Capability::Unrestricted},
        {"*", Capability::Unrestricted},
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
        if (found->second == Capability::Internals && manifest.internals.empty())
        {
            return false;
        }
        manifest.grants.push_back(name == "*" ? std::string("unrestricted") : name);
        manifest.capabilities |= static_cast<std::uint32_t>(found->second);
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
    constexpr int kSafeLimit = std::numeric_limits<int>::max() / 2;
    if (*min < -kSafeLimit || *max > kSafeLimit || *step > kSafeLimit)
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
    auto choices = Strings(table, table.contains("options") ? "options" : "choices");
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

bool ReadCondition(const toml::table& table, std::string_view key, const std::vector<Setting>& rows,
                   std::optional<Setting::Condition>& out)
{
    if (!table.contains(key))
    {
        return true;
    }
    const auto* test = table[key].as_table();
    if (!test || test->size() != 1)
    {
        return false;
    }
    const auto entry = test->begin();
    const auto& [name, node] = *entry;
    const auto it = std::ranges::find(rows, name.str(), &Setting::key);
    if (it == rows.end() || !it->IsValue())
    {
        return false;
    }
    std::optional<int> value;
    if (it->type == SettingType::Choice)
    {
        const auto choice = std::ranges::find(it->choices, node.value_or(std::string{}));
        if (choice != it->choices.end())
        {
            value = static_cast<int>(choice - it->choices.begin());
        }
    }
    else if (it->type == SettingType::Bool)
    {
        value = node.value_exact<bool>();
    }
    else
    {
        value = Integer(*test, name.str());
    }
    if (!value || *value < it->min || *value > it->max)
    {
        return false;
    }
    out = Setting::Condition{static_cast<std::size_t>(it - rows.begin()), *value};
    return true;
}

bool ReadOptions(const toml::table& table, Setting& setting, std::size_t remaining)
{
    setting.type = SettingType::Choice;
    const auto labels = Strings(table, "labels");
    if (!labels || !ReadChoice(table, setting))
    {
        return false;
    }
    setting.labels = *labels;
    return remaining == 2U + static_cast<std::size_t>(table.contains("labels")) &&
           (!table.contains("labels") ||
            (labels->size() == setting.choices.size() &&
             std::ranges::all_of(*labels, [](const auto& text) { return Text(text, kMaxText); })));
}

bool ReadWidget(const toml::table& table, Setting& setting, std::size_t remaining)
{
    const auto type = table["type"].value_or(std::string_view{});
    if (type == "bool" || type == "toggle")
    {
        return remaining == 1 && ReadBool(table, setting);
    }
    if (type == "int" || type == "slider")
    {
        setting.type = SettingType::Int;
        setting.unit = table["unit"].value_or(std::string{});
        const auto range = 3UZ + static_cast<std::size_t>(table.contains("step")) +
                           static_cast<std::size_t>(table.contains("unit"));
        return remaining == range && (!table.contains("unit") || Text(setting.unit, kMaxKey)) &&
               ReadInt(table, setting);
    }
    if (type == "choice" || type == "enum")
    {
        return ReadOptions(table, setting, remaining);
    }
    return false;
}

bool ReadKind(const toml::table& table, Setting& setting, std::size_t remaining)
{
    if (remaining != 0)
    {
        return ReadWidget(table, setting, remaining);
    }
    const auto type = table["type"].value_or(std::string_view{});
    if (type == "button" || type == "action")
    {
        setting.type = SettingType::Action;
    }
    else if (type == "section")
    {
        setting.type = SettingType::Section;
    }
    else if (type == "page" || type == "group" || type == "submenu")
    {
        setting.type = SettingType::Page;
    }
    else
    {
        return false;
    }
    return true;
}

bool ReadSettingHeader(const toml::table& table, const std::vector<Setting>& rows, Setting& setting)
{
    setting.key = table["key"].value_or(std::string{});
    setting.label = table["label"].value_or(std::string{});
    setting.help = table["help"].value_or(std::string{});
    setting.parent = table["parent"].value_or(std::string{});
    return rows.size() < kMaxSettings && Name(setting.key, "_", kMaxKey) &&
           Text(setting.label, kMaxText) &&
           (!table.contains("help") || Text(setting.help, kMaxHelp)) &&
           std::ranges::find(rows, setting.key, &Setting::key) == rows.end();
}

bool ReadSettingPlacement(const toml::table& table, const std::vector<Setting>& rows,
                          Setting& setting)
{
    if (table.contains("parent"))
    {
        const auto it = std::ranges::find(rows, setting.parent, &Setting::key);
        if (it == rows.end() || it->type != SettingType::Page)
        {
            return false;
        }
    }
    if (!ReadPlacement(table, setting))
    {
        return false;
    }
    return !table.contains("parent") || setting.placement.empty();
}

bool ReadSettingOrder(const toml::table& table, std::size_t row_count, Setting& setting)
{
    if (!table.contains("order"))
    {
        setting.order = static_cast<int>(row_count);
        return true;
    }
    const auto order = Integer(table, "order");
    if (!order || *order < kMinSettingOrder || *order > kMaxSettingOrder)
    {
        return false;
    }
    setting.order = *order;
    return true;
}

bool ReadSettingSection(const toml::table& table, Setting& setting)
{
    if (!table.contains("section"))
    {
        return true;
    }
    const auto section = table["section"].value_exact<std::string>();
    if (!section || !Text(*section, kMaxSection))
    {
        return false;
    }
    setting.section = *section;
    return true;
}

bool ReadSettingConditionsAndKind(const toml::table& table, const std::vector<Setting>& rows,
                                  Setting& setting)
{
    constexpr std::array kExtra{"help",      "parent",     "visible_when", "enabled_when",
                                "placement", "menu_group", "order",        "section"};
    const auto common = 3UZ + static_cast<std::size_t>(std::ranges::count_if(
                                  kExtra, [&](const auto* key) { return table.contains(key); }));
    return ReadCondition(table, "visible_when", rows, setting.visible_when) &&
           ReadCondition(table, "enabled_when", rows, setting.enabled_when) &&
           ReadKind(table, setting, table.size() - common);
}

bool ReadSetting(const toml::table& table, std::vector<Setting>& rows)
{
    Setting setting;
    if (!ReadSettingHeader(table, rows, setting) || !ReadSettingPlacement(table, rows, setting) ||
        !ReadSettingOrder(table, rows.size(), setting) || !ReadSettingSection(table, setting) ||
        !ReadSettingConditionsAndKind(table, rows, setting))
    {
        return false;
    }
    rows.push_back(std::move(setting));
    return true;
}

bool ReadSettings(const toml::table& root, Manifest& manifest)
{
    if (!root.contains("settings"))
    {
        return true;
    }
    const auto* array = root["settings"].as_array();
    if (!array)
    {
        return false;
    }
    for (const auto& node : *array)
    {
        const auto* table = node.as_table();
        if (!table || !ReadSetting(*table, manifest.settings))
        {
            return false;
        }
    }
    manifest.declared = manifest.settings.size();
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
    constexpr std::array<std::string_view, 31> kKeys{
        "schema",       "api_version",     "id",        "name",          "description",
        "api",          "scripts",         "internals", "version",       "dependencies",
        "settings",     "capabilities",    "author",    "category",      "min_engine_version",
        "heap_mb",      "interrupts",      "native",    "theme",         "profile",
        "localization", "emblem",          "font",      "textures",      "movie",
        "media",        "default_enabled", "ui_layout", "scaling_rules", "brightmaps",
        "mapping"};
    return std::ranges::all_of(root, [&](const auto& entry)
                               { return std::ranges::contains(kKeys, entry.first.str()); });
}

bool HasUnifiedSchemaVersion(const toml::table& root)
{
    const bool has_schema = root.contains("schema");
    const bool has_api_ver = root.contains("api_version");
    if (!has_schema && !has_api_ver)
    {
        return false;
    }
    if (has_schema && root["schema"].value_exact<std::int64_t>() != kBaseSchemaVersion)
    {
        return false;
    }
    if (has_api_ver && root["api_version"].value_exact<std::int64_t>() != kBaseSchemaVersion)
    {
        return false;
    }
    return true;
}

bool HasScriptSection(const toml::table& root)
{
    if (root.contains("api"))
    {
        return true;
    }
    return root.contains("scripts") && root["scripts"].value_exact<bool>() == true;
}

bool ValidRelativePath(std::string_view path)
{
    constexpr auto kDelete = 0x7F;
    if (path.empty() || path.size() > kMaxText || path.front() == '/' || path.back() == '/' ||
        path.contains('\\') || path.contains(':') || path.contains(".."))
    {
        return false;
    }
    return std::ranges::none_of(path, [](char c)
                                { return static_cast<unsigned char>(c) < ' ' || c == kDelete; });
}

bool OptionalSafePath(const toml::table& root, std::string_view key,
                      std::optional<std::string>& out)
{
    if (!root.contains(key))
    {
        return true;
    }
    auto value = root[key].value_exact<std::string>();
    if (!value || !ValidRelativePath(*value))
    {
        return false;
    }
    out = std::move(*value);
    return true;
}

bool ReadOptionalPackMeta(const toml::table& root, PackManifest& pack)
{
    if (root.contains("default_enabled"))
    {
        const auto enabled = root["default_enabled"].value_exact<bool>();
        if (!enabled)
        {
            return false;
        }
        pack.default_enabled = *enabled;
    }
    return OptionalSafePath(root, "ui_layout", pack.ui_layout) &&
           OptionalSafePath(root, "scaling_rules", pack.scaling_rules) &&
           OptionalSafePath(root, "brightmaps", pack.brightmaps) &&
           OptionalSafePath(root, "mapping", pack.mapping);
}

bool ValidSymbolName(std::string_view sym)
{
    if (sym.empty() || sym.size() > kMaxKey)
    {
        return false;
    }
    const char first = sym.front();
    const bool first_ok =
        (first >= 'A' && first <= 'Z') || (first >= 'a' && first <= 'z') || first == '_';
    if (!first_ok)
    {
        return false;
    }
    return std::ranges::all_of(sym,
                               [](char c)
                               {
                                   return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                                          (c >= '0' && c <= '9') || c == '_';
                               });
}

bool ValidSHA256Hex(std::string_view hex)
{
    constexpr std::size_t kSHA256HexLen = 64U;
    return hex.size() == kSHA256HexLen &&
           std::ranges::all_of(hex, [](char c)
                               { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); });
}

bool ReadNativePlatforms(const toml::table& table, NativePluginSpec& spec)
{
    if (!table.contains("platforms"))
    {
        return true;
    }
    const auto* plat = table["platforms"].as_table();
    constexpr std::size_t kMaxPlatformKey = 32U;
    if (plat == nullptr)
    {
        return false;
    }
    for (const auto& [k, v] : *plat)
    {
        const std::string_view key = k.str();
        const bool key_ok = !key.empty() && key.size() <= kMaxPlatformKey &&
                            std::ranges::all_of(key,
                                                [](char c)
                                                {
                                                    return (c >= 'a' && c <= 'z') ||
                                                           (c >= '0' && c <= '9') || c == '-' ||
                                                           c == '_';
                                                });
        auto digest = v.value_exact<std::string>();
        if (!key_ok || !digest || !ValidSHA256Hex(*digest))
        {
            return false;
        }
        spec.platforms.emplace(std::string(key), std::move(*digest));
    }
    return !spec.platforms.empty();
}

template <typename Validator>
bool ReadOptionalValidatedText(const toml::table& table, std::string_view key, Validator valid,
                               std::string& out)
{
    if (!table.contains(key))
    {
        return true;
    }
    auto value = table[key].value_exact<std::string>();
    if (!value || !valid(*value))
    {
        return false;
    }
    out = std::move(*value);
    return true;
}

bool ReadOptionalNativeSha(const toml::table& table, std::optional<std::string>& out)
{
    std::string sha256;
    if (!table.contains("sha256"))
    {
        return true;
    }
    if (!ReadOptionalValidatedText(table, "sha256", ValidSHA256Hex, sha256))
    {
        return false;
    }
    out = std::move(sha256);
    return true;
}

std::optional<NativePluginSpec> ReadNative(const toml::table& root)
{
    const auto* table = root["native"].as_table();
    if (table == nullptr)
    {
        return std::nullopt;
    }
    constexpr std::size_t kNativeKeyCount = 4U;
    constexpr std::array<std::string_view, kNativeKeyCount> kNativeKeys{"library", "entry",
                                                                        "sha256", "platforms"};
    if (!std::ranges::all_of(*table, [&](const auto& entry)
                             { return std::ranges::contains(kNativeKeys, entry.first.str()); }))
    {
        return std::nullopt;
    }
    NativePluginSpec spec;
    if (!ReadOptionalValidatedText(*table, "library", ValidRelativePath, spec.library) ||
        !ReadOptionalValidatedText(*table, "entry", ValidSymbolName, spec.entry) ||
        !ReadOptionalNativeSha(*table, spec.sha256) || !ReadNativePlatforms(*table, spec))
    {
        return std::nullopt;
    }
    if (spec.library.empty() && !spec.sha256 && spec.platforms.empty())
    {
        return std::nullopt;
    }
    return spec;
}

std::optional<Manifest> ReadScript(const toml::table& root)
{
    if (!KnownKeys(root))
    {
        return std::nullopt;
    }
    Manifest manifest;
    manifest.api =
        root.contains("api") ? root["api"].value_exact<std::int64_t>().value_or(0) : kAPIRevision;
    if (manifest.api < 1 || manifest.api > kAPIRevision || !ReadInternals(root, manifest) ||
        !OptionalText(root, "version", manifest.version) ||
        !OptionalText(root, "author", manifest.author) || !ReadDependencies(root, manifest) ||
        !ReadCapabilities(root, manifest) || !ReadSettings(root, manifest))
    {
        return std::nullopt;
    }
    constexpr int kMaxHeap = 512;
    constexpr int kMinHeap = 1;
    constexpr int kMaxInterrupts = 100000000;
    if (root.contains("heap_mb"))
    {
        manifest.heap_mb = Integer(root, "heap_mb").value_or(0);
    }
    if (root.contains("interrupts"))
    {
        manifest.interrupts = Integer(root, "interrupts").value_or(-1);
    }
    if (manifest.heap_mb < kMinHeap || manifest.heap_mb > kMaxHeap || manifest.interrupts < 0 ||
        manifest.interrupts > kMaxInterrupts)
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
    constexpr std::size_t kIdentityFieldCount = 3;
    const bool asset = root.contains("emblem") || root.contains("font");
    const bool textures = root.contains("textures");
    const bool movie = root.contains("movie");
    const bool media = root.contains("media");
    const auto primary = static_cast<std::size_t>(root.contains("theme")) +
                         static_cast<std::size_t>(root.contains("profile")) +
                         static_cast<std::size_t>(root.contains("localization")) +
                         static_cast<std::size_t>(textures) + static_cast<std::size_t>(movie);
    const auto aux = static_cast<std::size_t>(root.contains("ui_layout")) +
                     static_cast<std::size_t>(root.contains("scaling_rules")) +
                     static_cast<std::size_t>(root.contains("brightmaps")) +
                     static_cast<std::size_t>(root.contains("mapping")) +
                     static_cast<std::size_t>(root.contains("media"));
    const auto meta = static_cast<std::size_t>(root.contains("description")) +
                      static_cast<std::size_t>(root.contains("version")) +
                      static_cast<std::size_t>(root.contains("author")) +
                      static_cast<std::size_t>(root.contains("category")) +
                      static_cast<std::size_t>(root.contains("min_engine_version")) +
                      static_cast<std::size_t>(root.contains("default_enabled"));
    const bool valid_primary = (primary == 1U) ||
                               (primary == 2U && textures && root.contains("profile")) ||
                               (primary == 0U && aux >= 1U);
    const auto count = kIdentityFieldCount + meta + primary + aux + static_cast<std::size_t>(asset);
    return valid_primary && root.size() == count &&
           (!root.contains("emblem") || root.contains("theme")) &&
           (!root.contains("font") || root.contains("localization")) &&
           (!textures || (root["textures"].value_exact<bool>() == true && !root.contains("theme") &&
                          !root.contains("localization") && !asset)) &&
           (!movie || root["movie"].value_exact<bool>() == true) &&
           (!media || root["media"].value_exact<bool>() == true);
}

bool BundleShape(const toml::table& root)
{
    constexpr std::size_t kFieldCount = 4;
    const auto meta = static_cast<std::size_t>(root.contains("description")) +
                      static_cast<std::size_t>(root.contains("version")) +
                      static_cast<std::size_t>(root.contains("author")) +
                      static_cast<std::size_t>(root.contains("category")) +
                      static_cast<std::size_t>(root.contains("min_engine_version"));
    const auto count = kFieldCount + meta;
    return root.size() == count && HasUnifiedSchemaVersion(root);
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

constexpr std::size_t kNoEdge = std::numeric_limits<std::size_t>::max();

struct DependencyGraph
{
    std::vector<std::size_t> head;
    std::vector<std::size_t> to;
    std::vector<std::size_t> next_edge;
    std::vector<std::size_t> indegree;
};

std::expected<DependencyGraph, std::string> BuildDependencyGraph(std::span<const Node> mods)
{
    const std::size_t count = mods.size();
    ankerl::unordered_dense::map<std::string_view, std::size_t> index_by_id;
    index_by_id.reserve(count);
    for (std::size_t i = 0; i < count; ++i)
    {
        // Keep the first matching index if duplicate IDs are supplied.
        index_by_id.try_emplace(mods[i].id, i);
    }

    DependencyGraph graph;
    graph.head.assign(count, kNoEdge);
    graph.indegree.assign(count, 0U);
    graph.to.reserve(count);
    graph.next_edge.reserve(count);
    for (std::size_t i = 0; i < count; ++i)
    {
        const auto& mod = mods[i];
        if (!mod.manifest)
        {
            return std::unexpected(std::format("Mod {} is missing parsed manifest", mod.id));
        }
        for (const auto& dependency : mod.manifest->dependencies)
        {
            const auto found = index_by_id.find(dependency.id);
            const bool present = found != index_by_id.end();
            if (auto violation = Violation(mod, dependency, present))
            {
                return std::unexpected(std::move(*violation));
            }
            const bool ordered = dependency.kind == DependencyKind::Required ||
                                 dependency.kind == DependencyKind::Optional;
            if (present && ordered)
            {
                const std::size_t dep = found->second;
                graph.to.push_back(i);
                graph.next_edge.push_back(graph.head[dep]);
                graph.head[dep] = graph.to.size() - 1U;
                ++graph.indegree[i];
            }
        }
    }
    return graph;
}

bool HasPayloadKeys(const toml::table& root)
{
    constexpr std::array<std::string_view, 10> kPayloadKeys{
        "theme",    "profile",   "localization",  "emblem",     "font",
        "textures", "ui_layout", "scaling_rules", "brightmaps", "mapping"};
    return std::ranges::any_of(kPayloadKeys, [&](const auto key) { return root.contains(key); });
}

bool ReadOptionalTrueFlag(const toml::table& root, std::string_view key, bool& out)
{
    if (!root.contains(key))
    {
        return true;
    }
    if (root[key].value_exact<bool>() != true)
    {
        return false;
    }
    out = true;
    return true;
}

bool ReadHybridPayload(const toml::table& root, PackManifest& pack)
{
    const bool ok =
        OptionalText(root, "theme", pack.theme) && OptionalText(root, "profile", pack.profile) &&
        OptionalText(root, "localization", pack.localization) &&
        OptionalText(root, "emblem", pack.emblem) && OptionalText(root, "font", pack.font);
    if (!ok || (root.contains("emblem") && !root.contains("theme")) ||
        (root.contains("font") && !root.contains("localization")))
    {
        return false;
    }
    return ReadOptionalTrueFlag(root, "textures", pack.textures) &&
           ReadOptionalTrueFlag(root, "movie", pack.movie) &&
           ReadOptionalTrueFlag(root, "media", pack.media);
}

bool ReadPackPayload(const toml::table& root, PackManifest& pack)
{
    if (pack.native)
    {
        const std::size_t expected = 4UZ + static_cast<std::size_t>(root.contains("description")) +
                                     static_cast<std::size_t>(root.contains("version")) +
                                     static_cast<std::size_t>(root.contains("author")) +
                                     static_cast<std::size_t>(root.contains("category")) +
                                     static_cast<std::size_t>(root.contains("min_engine_version")) +
                                     static_cast<std::size_t>(root.contains("default_enabled")) +
                                     static_cast<std::size_t>(root.contains("scripts"));
        return root.size() == expected;
    }
    const bool payload =
        OptionalText(root, "theme", pack.theme) && OptionalText(root, "profile", pack.profile) &&
        OptionalText(root, "localization", pack.localization) &&
        OptionalText(root, "emblem", pack.emblem) && OptionalText(root, "font", pack.font);
    if (!payload || !PackShape(root))
    {
        return false;
    }
    pack.textures = root.contains("textures");
    pack.movie = root.contains("movie");
    pack.media = root.contains("media");
    return true;
}

bool ReadPackMetadata(const toml::table& root, PackManifest& pack)
{
    return HasUnifiedSchemaVersion(root) && ReadIdentity(root, pack) &&
           OptionalText(root, "version", pack.version) &&
           OptionalText(root, "author", pack.author) &&
           OptionalText(root, "category", pack.category) &&
           OptionalText(root, "min_engine_version", pack.min_engine_version) &&
           ReadOptionalPackMeta(root, pack);
}

std::optional<PackManifest> ReadPack(const toml::table& root)
{
    PackManifest pack;
    if (!ReadPackMetadata(root, pack))
    {
        return std::nullopt;
    }
    if (root.contains("native"))
    {
        pack.native = ReadNative(root);
        if (!pack.native)
        {
            return std::nullopt;
        }
    }
    if (HasScriptSection(root))
    {
        pack.script = ReadScript(root);
        if (!pack.script || (HasPayloadKeys(root) && !ReadHybridPayload(root, pack)))
        {
            return std::nullopt;
        }
        return std::optional{std::move(pack)};
    }
    if (root.contains("scripts") && root["scripts"].value_exact<bool>() != false)
    {
        return std::nullopt;
    }
    return ReadPackPayload(root, pack) ? std::optional{std::move(pack)} : std::nullopt;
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

bool AppendSetting(Manifest& manifest, std::string_view text)
{
    const auto parsed = toml::parse(text);
    return parsed && ReadSetting(parsed.table(), manifest.settings);
}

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
    const std::size_t count = mods.size();
    if (count == 0U)
    {
        return std::vector<std::size_t>{};
    }
    auto graph = BuildDependencyGraph(mods);
    if (!graph)
    {
        return std::unexpected(std::move(graph.error()));
    }
    std::vector<std::size_t> initial_ready;
    initial_ready.reserve(count);
    for (std::size_t i = 0; i < count; ++i)
    {
        if (graph->indegree[i] == 0U)
        {
            initial_ready.push_back(i);
        }
    }
    const auto worse = [mods](std::size_t lhs, std::size_t rhs) noexcept
    { return mods[lhs].id != mods[rhs].id ? mods[lhs].id > mods[rhs].id : lhs > rhs; };
    std::priority_queue<std::size_t, std::vector<std::size_t>, decltype(worse)> ready(
        worse, std::move(initial_ready));
    std::vector<std::size_t> order;
    order.reserve(count);
    while (!ready.empty())
    {
        const std::size_t next = ready.top();
        ready.pop();
        order.push_back(next);
        for (std::size_t edge = graph->head[next]; edge != kNoEdge; edge = graph->next_edge[edge])
        {
            const std::size_t dependent = graph->to[edge];
            if (--graph->indegree[dependent] == 0U)
            {
                ready.push(dependent);
            }
        }
    }
    if (order.size() < count)
    {
        return std::unexpected(std::string("Mod dependencies form a cycle"));
    }
    return order;
}
} // namespace modding
