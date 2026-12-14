#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace modding::v1
{
inline constexpr std::int64_t kApiRevision = 1;

enum class Capability : std::uint8_t
{
    PartyWrite = 1U << 0U,
    BattleWrite = 1U << 1U,
    WalletWrite = 1U << 2U,
    InventoryWrite = 1U << 3U,
    TextRead = 1U << 4U,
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
};

struct Manifest
{
    std::int64_t api = 0;
    std::vector<std::string> internals;
    std::optional<std::string> version;
    std::optional<std::string> author;
    std::uint8_t capabilities = 0;
    std::vector<Dependency> dependencies;
    std::vector<Setting> settings;
};

struct PackManifest
{
    std::string id;
    std::string name;
    std::optional<std::string> description;
    std::optional<std::string> theme;
    std::optional<std::string> profile;
    std::optional<std::string> localization;
    std::optional<std::string> emblem;
    std::optional<std::string> font;
    std::optional<Manifest> script;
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
    const Manifest* manifest = nullptr;
};

[[nodiscard]] std::expected<std::vector<std::size_t>, std::string>
LoadOrder(std::span<const Node> mods);
} // namespace modding::v1
