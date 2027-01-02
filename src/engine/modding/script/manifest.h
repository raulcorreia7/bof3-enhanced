#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace modding
{
inline constexpr std::int64_t kBaseSchemaVersion = 1;
inline constexpr std::int64_t kAPIRevision = kBaseSchemaVersion;

enum class Capability : std::uint32_t
{
    PartyWrite = 1U << 0U,
    BattleWrite = 1U << 1U,
    WalletWrite = 1U << 2U,
    InventoryWrite = 1U << 3U,
    TextRead = 1U << 4U,
    DataWrite = 1U << 5U,
    Internals = 1U << 6U,
    TextWrite = 1U << 7U,
    FieldWrite = 1U << 8U,
    AudioWrite = 1U << 9U,
    SettingsWrite = 1U << 10U,
    InputWrite = 1U << 11U,
    RenderWrite = 1U << 12U,
    DevWrite = 1U << 13U,
    AssetRead = 1U << 14U,
    Unrestricted = 1U << 15U,
};

enum class DependencyKind : std::uint8_t
{
    Required,
    Optional,
    Incompatible,
    Unordered,
};

struct Dependency
{
    std::string id;
    DependencyKind kind = DependencyKind::Required;
};

enum class SettingType : std::uint8_t
{
    Bool,
    Int,
    Choice,
    Action,
    Section,
    Page,
};

struct Setting
{
    std::string key;
    std::string label;
    std::string help;
    SettingType type = SettingType::Bool;
    int initial = 0;
    int min = 0;
    int max = 1;
    int step = 1;
    std::vector<std::string> choices;
    std::vector<std::string> labels;
    std::string unit;
    std::string parent;
    std::string placement;
    std::string section;
    int order = 0;

    struct Condition
    {
        std::size_t index;
        int value;
    };

    std::optional<Condition> visible_when;
    std::optional<Condition> enabled_when;

    [[nodiscard]] bool IsValue() const
    {
        return type == SettingType::Bool || type == SettingType::Choice || type == SettingType::Int;
    }
};

struct ModOrder
{
    std::vector<Dependency> dependencies;
    int priority = 0;
};

struct Manifest
{
    std::int64_t api = 0;
    std::vector<std::string> internals;
    std::optional<std::string> version;
    std::optional<std::string> author;
    std::uint32_t capabilities = 0;
    std::vector<std::string> grants;
    int heap_mb = 0;
    int interrupts = 0;
    std::vector<Setting> settings;
    std::size_t declared = 0;
};

bool AppendSetting(Manifest& manifest, std::string_view text);

struct NativePluginSpec
{
    std::string library;
    std::string entry = "EngineNativeModInit";
    std::optional<std::string> sha256;
    std::map<std::string, std::string, std::less<>> platforms{};
};

struct PackManifest
{
    ModOrder order;
    std::string id;
    std::string name;
    std::optional<std::string> description;
    std::optional<std::string> version;
    std::optional<std::string> author;
    std::optional<std::string> category;
    std::optional<std::string> min_engine_version;
    std::optional<std::string> theme;
    std::optional<std::string> profile;
    std::optional<std::string> localization;
    std::optional<std::string> emblem;
    std::optional<std::string> font;
    std::optional<std::string> ui_layout;
    std::optional<std::string> scaling_rules;
    std::optional<std::string> brightmaps;
    std::optional<std::string> mapping;
    bool default_enabled = false;
    bool textures = false;
    bool movie = false;
    bool media = false;
    std::optional<Manifest> script;
    std::optional<NativePluginSpec> native;
};

enum class BundleKind : std::uint8_t
{
    Themes,
    Languages,
};

struct BundleEntry
{
    std::string id;
    std::string name;
    bool flagged = false;
};

struct BundleManifest
{
    std::string id;
    std::string name;
    std::optional<std::string> description;
    BundleKind kind = BundleKind::Themes;
    std::vector<BundleEntry> entries;
};

[[nodiscard]] std::optional<std::variant<PackManifest, BundleManifest>>
ParseCatalogManifest(std::string_view text);

struct Node
{
    std::string_view id;
    const ModOrder* manifest = nullptr;
};

[[nodiscard]] std::expected<std::vector<std::size_t>, std::string>
LoadOrder(std::span<const Node> mods);
} // namespace modding
