#include "engine/modding/mod_manager.h"

#include "engine/assets/pack_archive.h"
#include "engine/core/fs/fs.h"
#include "engine/core/log/log.h"
#include "engine/core/math/hash.h"
#include "engine/core/math/sha256.h"
#include "engine/core/memory/string_map.h"
#include "engine/data/data_loaders.h"
#include "engine/layout/hud_layout.h"
#include "engine/media/brightmap_rules.h"
#include "engine/modding/mod_catalog.h"
#include "engine/modding/mod_profile.h"
#include "engine/modding/native_mod_loader.h"
#include "engine/modding/script/manifest.h"
#include "engine/platform/os/os.h"
#include "engine/platform/window/host.h"
#include "engine/platform/window/shared_library.h"
#include "engine/runtime/game_module_loader.h"
#include "engine/settings/options.h"
#include "sdk/runtime/mod_ui.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <format>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace modding
{
using namespace runtime;

namespace
{
std::vector<std::filesystem::path> ArchivePaths(std::span<const InstalledMod> items,
                                                bool ModPack::* payload)
{
    std::vector<std::filesystem::path> paths;
    for (const auto& item : items)
    {
        const auto& pack = item.pack;
        if (item.enabled && pack.*payload && pack.from_archive && !pack.source_path.empty())
        {
            paths.push_back(pack.source_path);
        }
    }
    return paths;
}

std::pair<std::string_view, std::string_view> AuxiliaryKey(const ModPack& pack) noexcept
{
    if (!pack.ui_layout.empty())
    {
        return {"ui_layout", pack.ui_layout};
    }
    if (!pack.scaling_rules.empty())
    {
        return {"scaling_rules", pack.scaling_rules};
    }
    if (!pack.brightmaps.empty())
    {
        return {"brightmaps", pack.brightmaps};
    }
    if (!pack.mapping.empty())
    {
        return {"mapping", pack.mapping};
    }
    return {"profile", pack.profile};
}

std::pair<std::string_view, std::string_view> ResolveSelectionPayload(const ModPack& pack,
                                                                      std::string& scratch)
{
    if (pack.mod)
    {
        scratch = pack.manifest_text;
        for (const auto& [name, text] : pack.scripts)
        {
            scratch.append(1, '\0').append(name).append(1, '\0').append(text);
        }
        return {"script", scratch};
    }
    if (!pack.theme.empty())
    {
        return {"theme", pack.theme};
    }
    if (!pack.localization.empty())
    {
        return {"localization", pack.localization};
    }
    if (pack.textures)
    {
        scratch = pack.profile + '\0' + pack.texture_digest;
        return {"textures", scratch};
    }
    if (pack.native)
    {
        return {"native", pack.manifest_text};
    }
    return AuxiliaryKey(pack);
}

std::string SelectionKey(const ModPack& pack)
{
    std::string source;
    const auto [kind, data] = ResolveSelectionPayload(pack, source);
    std::string combined;
    combined.reserve(data.size() + 3U + pack.font_hex.size() + pack.ui_layout.size() +
                     pack.scaling_rules.size());
    combined.append(data).push_back('\0');
    combined.append(pack.font_hex);
    if (kind != "ui_layout" && !pack.ui_layout.empty())
    {
        combined.push_back('\0');
        combined.append(pack.ui_layout);
    }
    if (kind != "scaling_rules" && !pack.scaling_rules.empty())
    {
        combined.push_back('\0');
        combined.append(pack.scaling_rules);
    }
    const std::string digest = core::hash::Sha256::Hex(combined);
    return std::format("{} {} {}", pack.id, kind, digest);
}

std::set<std::string> ReadSelection(const std::filesystem::path& file,
                                    std::size_t max_lines = 4U * kMaxCatalogPacks)
{
    constexpr std::size_t kMaxSelectionBytes = 4UZ * 1024UZ * 1024UZ;
    std::set<std::string> keys;
    if (file.empty())
    {
        return keys;
    }
    const auto bytes = core::fs::ReadFileBytes(file, nullptr, kMaxSelectionBytes);
    if (!bytes)
    {
        return keys;
    }
    std::string_view remaining(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    while (!remaining.empty() && keys.size() < max_lines)
    {
        const std::size_t nl = remaining.find('\n');
        std::string_view line = nl == std::string_view::npos ? remaining : remaining.substr(0U, nl);
        if (!line.empty() && line.back() == '\r')
        {
            line.remove_suffix(1U);
        }
        keys.emplace(line);
        if (nl == std::string_view::npos)
        {
            break;
        }
        remaining.remove_prefix(nl + 1U);
    }
    return keys;
}

bool IsDefaultAutoEnableEligible(const ModPack& pack) noexcept
{
    return pack.default_enabled && !pack.mod.has_value() && pack.scripts.empty() &&
           !pack.native.has_value();
}

bool ValidDisplayPayload(const ModPack& pack)
{
    return (pack.theme.empty() || runtime::ValidateModThemeUi(pack.theme)) &&
           (pack.ui_layout.empty() || runtime::ValidateWidescreenHUDLayout(pack.ui_layout)) &&
           (pack.scaling_rules.empty() ||
            runtime::data::ValidateScalingConfigTOML(pack.scaling_rules)) &&
           (pack.brightmaps.empty() ||
            ValidateBrightmapRules(pack.brightmaps, pack.brightmap_rules, pack.mapping)) &&
           (pack.localization.empty() ||
            runtime::ValidateModCatalogUi(pack.localization, pack.font_hex));
}

bool WriteLines(const std::filesystem::path& file, std::string_view contents)
{
    return core::fs::EnsureParentDir(file) &&
           core::fs::WriteFileAtomic(file, core::hash::AsBytes(contents));
}

std::string ValueKey(const ModPack& pack, const modding::Setting& setting)
{
    return std::format("{} {}", pack.id, setting.key);
}

constexpr std::size_t kNoEdge = std::numeric_limits<std::size_t>::max();
constexpr std::array kExclusivePayloads{
    &ModPack::theme,     &ModPack::profile,    &ModPack::localization,
    &ModPack::ui_layout, &ModPack::brightmaps, &ModPack::scaling_rules,
};
constexpr std::size_t kSlotCount = kExclusivePayloads.size();

std::array<bool, kSlotCount> PackSlots(const ModPack& pack) noexcept
{
    std::array<bool, kSlotCount> slots{};
    std::ranges::transform(kExclusivePayloads, slots.begin(),
                           [&pack](auto field) { return !(pack.*field).empty(); });
    return slots;
}

bool HasSlot(const ModPack& pack) noexcept
{
    return std::ranges::any_of(kExclusivePayloads,
                               [&pack](auto field) { return !(pack.*field).empty(); });
}

bool SameSlot(const ModPack& lhs, const ModPack& rhs) noexcept
{
    return std::ranges::any_of(kExclusivePayloads, [&](auto field)
                               { return !(lhs.*field).empty() && !(rhs.*field).empty(); });
}

struct AdjacencyList
{
    std::vector<std::size_t> head;
    std::vector<std::size_t> to;
    std::vector<std::size_t> next;

    explicit AdjacencyList(std::size_t count) : head(count, kNoEdge) {}

    void Add(std::size_t from, std::size_t dest)
    {
        to.push_back(dest);
        next.push_back(head[from]);
        head[from] = to.size() - 1U;
    }

    template <class Fn> void ForEach(std::size_t from, Fn&& fn) const
    {
        for (std::size_t edge = head[from]; edge != kNoEdge; edge = next[edge])
        {
            fn(to[edge]);
        }
    }
};

class ActivationIndex
{
public:
    explicit ActivationIndex(std::span<const InstalledMod> items)
        : m_items(items), m_active(items.size(), 0U), m_missing_req(items.size(), 0U),
          m_incompat_count(items.size(), 0U), m_active_ordered_deps(items.size(), 0U),
          m_active_ordered_dependents(items.size(), 0U), m_self_cycle(items.size(), 0U),
          m_self_incompat(items.size(), 0U), m_req_dependents(items.size()),
          m_ordered_deps(items.size()), m_ordered_dependents(items.size()),
          m_incompat_peers(items.size()), m_incompat_declarers(items.size()),
          m_stamps(items.size(), 0U)
    {
        const std::size_t count = items.size();
        m_index_by_id.reserve(count);
        for (std::size_t i = 0; i < count; ++i)
        {
            m_index_by_id.try_emplace(items[i].pack.id, i);
            if (items[i].enabled)
            {
                m_active[i] = 1U;
                AddSlotOccupancy(i);
            }
        }
        for (std::size_t i = 0; i < count; ++i)
        {
            if (items[i].pack.mod)
            {
                IndexDependencies(i, *items[i].pack.mod);
            }
        }
    }

    [[nodiscard]] bool ConflictsWithActive(const ModPack& pack) const noexcept
    {
        const auto slots = PackSlots(pack);
        for (std::size_t s = 0; s < kSlotCount; ++s)
        {
            if (slots[s] && !m_slot_items[s].empty())
            {
                return true;
            }
        }
        return false;
    }

    [[nodiscard]] bool IsQuickReady(std::size_t index) const noexcept
    {
        return m_missing_req[index] == 0U && m_incompat_count[index] == 0U &&
               !m_self_cycle[index] && !m_self_incompat[index];
    }

    [[nodiscard]] bool CanEnable(std::size_t index)
    {
        return IsQuickReady(index) && !WouldCreateCycle(index);
    }

    template <class NotifyFn> bool OnEnabled(std::size_t index, NotifyFn&& notify)
    {
        bool disabled_any = false;
        if (HasSlot(m_items[index].pack))
        {
            const auto slots = PackSlots(m_items[index].pack);
            std::vector<std::size_t> disabled;
            for (std::size_t s = 0; s < kSlotCount; ++s)
            {
                if (!slots[s])
                {
                    continue;
                }
                for (const std::size_t other : m_slot_items[s])
                {
                    if (other != index && m_active[other] && !m_items[other].enabled)
                    {
                        disabled.push_back(other);
                    }
                }
            }
            for (const std::size_t other : disabled)
            {
                if (m_active[other])
                {
                    disabled_any = true;
                    SetActive(other, false, notify);
                }
            }
        }
        SetActive(index, true, notify);
        return disabled_any;
    }

    [[nodiscard]] std::optional<std::string> DescribeFailure(std::size_t index)
    {
        if (!m_items[index].pack.mod)
        {
            return std::nullopt;
        }
        if (const auto earlier = FirstActiveDeclarer(index, 0U, index))
        {
            return std::format("{} is incompatible with {}", m_items[*earlier].pack.id,
                               m_items[index].pack.id);
        }
        const auto& mod = m_items[index];
        for (const auto& dep : mod.pack.mod->dependencies)
        {
            const auto found = m_index_by_id.find(dep.id);
            const bool is_self = dep.id == mod.pack.id;
            const bool present =
                is_self || (found != m_index_by_id.end() && m_active[found->second]);
            if (dep.kind == DependencyKind::Incompatible && present)
            {
                return std::format("{} is incompatible with {}", mod.pack.id, dep.id);
            }
            const bool required =
                dep.kind == DependencyKind::Required || dep.kind == DependencyKind::Unordered;
            if (required && !present)
            {
                return std::format("{} requires {}", mod.pack.id, dep.id);
            }
        }
        if (const auto later = FirstActiveDeclarer(index, index + 1U, m_items.size()))
        {
            return std::format("{} is incompatible with {}", m_items[*later].pack.id,
                               m_items[index].pack.id);
        }
        if (m_self_cycle[index] || WouldCreateCycle(index))
        {
            return std::string("Mod dependencies form a cycle");
        }
        return std::nullopt;
    }

private:
    void IndexDependencies(std::size_t i, const Manifest& manifest)
    {
        for (const auto& dep : manifest.dependencies)
        {
            const auto found = m_index_by_id.find(dep.id);
            if (dep.kind == DependencyKind::Required || dep.kind == DependencyKind::Unordered)
            {
                if (found == m_index_by_id.end())
                {
                    ++m_missing_req[i];
                    continue;
                }
                const std::size_t d = found->second;
                if (d == i)
                {
                    if (dep.kind == DependencyKind::Required)
                    {
                        m_self_cycle[i] = 1U;
                    }
                    continue;
                }
                if (!m_active[d])
                {
                    ++m_missing_req[i];
                }
                m_req_dependents.Add(d, i);
                if (dep.kind == DependencyKind::Required)
                {
                    AddOrderedEdge(d, i);
                }
            }
            else if (dep.kind == DependencyKind::Optional && found != m_index_by_id.end())
            {
                const std::size_t d = found->second;
                if (d == i)
                {
                    m_self_cycle[i] = 1U;
                }
                else
                {
                    AddOrderedEdge(d, i);
                }
            }
            else if (dep.kind == DependencyKind::Incompatible && found != m_index_by_id.end())
            {
                const std::size_t d = found->second;
                if (d == i)
                {
                    m_self_incompat[i] = 1U;
                    continue;
                }
                m_incompat_peers.Add(d, i);
                m_incompat_peers.Add(i, d);
                m_incompat_declarers.Add(d, i);
                if (m_active[d])
                {
                    ++m_incompat_count[i];
                }
                if (m_active[i])
                {
                    ++m_incompat_count[d];
                }
            }
        }
    }

    void AddOrderedEdge(std::size_t dep, std::size_t mod)
    {
        m_ordered_deps.Add(mod, dep);
        m_ordered_dependents.Add(dep, mod);
        if (m_active[dep])
        {
            ++m_active_ordered_deps[mod];
        }
        if (m_active[mod])
        {
            ++m_active_ordered_dependents[dep];
        }
    }

    void AddSlotOccupancy(std::size_t index)
    {
        const auto slots = PackSlots(m_items[index].pack);
        for (std::size_t s = 0; s < kSlotCount; ++s)
        {
            if (slots[s])
            {
                m_slot_items[s].push_back(index);
            }
        }
    }

    void RemoveSlotOccupancy(std::size_t index)
    {
        const auto slots = PackSlots(m_items[index].pack);
        for (std::size_t s = 0; s < kSlotCount; ++s)
        {
            if (!slots[s])
            {
                continue;
            }
            auto& holders = m_slot_items[s];
            std::erase(holders, index);
        }
    }

    template <class NotifyFn> void SetActive(std::size_t index, bool enabled, NotifyFn&& notify)
    {
        const bool was_enabled = m_active[index] != 0U;
        if (was_enabled == enabled)
        {
            return;
        }
        m_active[index] = enabled ? 1U : 0U;
        if (enabled)
        {
            AddSlotOccupancy(index);
            m_req_dependents.ForEach(index,
                                     [&](std::size_t dep)
                                     {
                                         if (--m_missing_req[dep] == 0U)
                                         {
                                             notify(dep);
                                         }
                                     });
            m_incompat_peers.ForEach(index, [&](std::size_t peer) { ++m_incompat_count[peer]; });
            m_ordered_dependents.ForEach(index,
                                         [&](std::size_t dep) { ++m_active_ordered_deps[dep]; });
            m_ordered_deps.ForEach(index,
                                   [&](std::size_t pre) { ++m_active_ordered_dependents[pre]; });
            return;
        }
        RemoveSlotOccupancy(index);
        m_req_dependents.ForEach(index, [&](std::size_t dep) { ++m_missing_req[dep]; });
        m_incompat_peers.ForEach(index,
                                 [&](std::size_t peer)
                                 {
                                     if (--m_incompat_count[peer] == 0U)
                                     {
                                         notify(peer);
                                     }
                                 });
        m_ordered_dependents.ForEach(index,
                                     [&](std::size_t dep)
                                     {
                                         --m_active_ordered_deps[dep];
                                         notify(dep);
                                     });
        m_ordered_deps.ForEach(index,
                               [&](std::size_t pre)
                               {
                                   --m_active_ordered_dependents[pre];
                                   notify(pre);
                               });
    }

    [[nodiscard]] std::optional<std::size_t>
    FirstActiveDeclarer(std::size_t index, std::size_t begin, std::size_t end) const noexcept
    {
        std::size_t best = end;
        m_incompat_declarers.ForEach(index,
                                     [&](std::size_t declarer)
                                     {
                                         if (declarer >= begin && declarer < best &&
                                             m_active[declarer])
                                         {
                                             best = declarer;
                                         }
                                     });
        return best < end ? std::optional{best} : std::nullopt;
    }

    [[nodiscard]] bool WouldCreateCycle(std::size_t candidate)
    {
        if (m_active_ordered_deps[candidate] == 0U || m_active_ordered_dependents[candidate] == 0U)
        {
            return false;
        }
        if (m_stamp_gen > std::numeric_limits<std::uint32_t>::max() - 2U)
        {
            std::ranges::fill(m_stamps, 0U);
            m_stamp_gen = 0U;
        }
        const std::uint32_t pred_mark = ++m_stamp_gen;
        const std::uint32_t visit_mark = ++m_stamp_gen;
        m_ordered_deps.ForEach(candidate,
                               [&](std::size_t dep)
                               {
                                   if (m_active[dep])
                                   {
                                       m_stamps[dep] = pred_mark;
                                   }
                               });
        m_stack.clear();
        bool cycle = false;
        m_ordered_dependents.ForEach(candidate,
                                     [&](std::size_t succ)
                                     {
                                         if (cycle || !m_active[succ])
                                         {
                                             return;
                                         }
                                         if (m_stamps[succ] == pred_mark)
                                         {
                                             cycle = true;
                                             return;
                                         }
                                         if (m_stamps[succ] != visit_mark)
                                         {
                                             m_stamps[succ] = visit_mark;
                                             m_stack.push_back(succ);
                                         }
                                     });
        while (!cycle && !m_stack.empty())
        {
            const std::size_t current = m_stack.back();
            m_stack.pop_back();
            m_ordered_dependents.ForEach(current,
                                         [&](std::size_t next)
                                         {
                                             if (cycle || !m_active[next])
                                             {
                                                 return;
                                             }
                                             if (m_stamps[next] == pred_mark)
                                             {
                                                 cycle = true;
                                                 return;
                                             }
                                             if (m_stamps[next] != visit_mark)
                                             {
                                                 m_stamps[next] = visit_mark;
                                                 m_stack.push_back(next);
                                             }
                                         });
        }
        return cycle;
    }

    std::span<const InstalledMod> m_items;
    ankerl::unordered_dense::map<std::string_view, std::size_t> m_index_by_id;
    std::array<std::vector<std::size_t>, kSlotCount> m_slot_items;
    std::vector<std::uint8_t> m_active;
    std::vector<std::size_t> m_missing_req;
    std::vector<std::size_t> m_incompat_count;
    std::vector<std::size_t> m_active_ordered_deps;
    std::vector<std::size_t> m_active_ordered_dependents;
    std::vector<std::uint8_t> m_self_cycle;
    std::vector<std::uint8_t> m_self_incompat;
    AdjacencyList m_req_dependents;
    AdjacencyList m_ordered_deps;
    AdjacencyList m_ordered_dependents;
    AdjacencyList m_incompat_peers;
    AdjacencyList m_incompat_declarers;
    std::vector<std::uint32_t> m_stamps;
    std::vector<std::size_t> m_stack;
    std::uint32_t m_stamp_gen = 0U;
};
} // namespace

struct ModManager::Impl
{
    std::vector<InstalledMod> items;
    std::filesystem::path directory;
    std::filesystem::path selection;
    std::filesystem::path consent_file;
    std::filesystem::path values_file;
    std::filesystem::path storage_dir;
    std::set<std::string> consent;
    std::set<std::string> opted_out;
    std::map<std::string, std::string> values;
    ModProfile profile;
    std::set<std::pair<std::size_t, std::size_t>> changes;
    std::map<std::string, modding::LoadedNativeMod> native_mods;
    std::filesystem::path native_cache_dir;
    const runtime::NativeHookSeamOps* native_hooks = nullptr;
    bool has_scripts = false;
    bool start_pending = false;
    bool allow_native_mods = false;
    bool unrestricted_mods = false;
    bool vanilla = false;
    bool hardcore = false;
};

ModManager::ModManager() : m_impl(std::make_unique<Impl>()) {}

void ModManager::SetNativeHooks(const runtime::NativeHookSeamOps* native_hooks) noexcept
{
    if (m_impl->native_hooks == native_hooks)
    {
        return;
    }
    m_impl->native_hooks = native_hooks;
    // Plugin shutdown still needs the old module's hook table during a hot swap.
    for (const auto& item : m_impl->items)
    {
        if (m_impl->native_mods.erase(item.pack.id) != 0U && item.enabled && item.pack.native)
        {
            (void)LoadNativePlugin(item.pack);
        }
    }
}

void ModManager::SetAllowNativeMods(bool allow) noexcept
{
    m_impl->allow_native_mods = allow && !m_impl->vanilla && !m_impl->hardcore;
}

void ModManager::SetUnrestrictedMods(bool allow) noexcept
{
    m_impl->unrestricted_mods = allow && !m_impl->vanilla && !m_impl->hardcore;
}

bool ModManager::UnrestrictedMods() const noexcept
{
    return m_impl->unrestricted_mods;
}

std::filesystem::path ModManager::StorageDir() const noexcept
{
    return m_impl->storage_dir;
}

void ModManager::SetHardcore(bool hardcore) noexcept
{
    m_impl->hardcore = hardcore;
    if (m_impl->hardcore)
    {
        m_impl->allow_native_mods = false;
        m_impl->unrestricted_mods = false;
        UnloadNativeMods();
        if (std::ranges::any_of(m_impl->items, [](const auto& item)
                                { return item.enabled && !item.pack.scaling_rules.empty(); }))
        {
            (void)runtime::data::ApplyModScalingConfigTOML({});
        }
    }
}

void ModManager::SetNativeCacheDir(std::filesystem::path dir) noexcept
{
    m_impl->native_cache_dir = std::move(dir);
}

const std::filesystem::path& ModManager::SelectionPath() const noexcept
{
    return m_impl->selection;
}

bool ModManager::CanInstall() const
{
    return !m_impl->directory.empty();
}

const std::filesystem::path& ModManager::Directory() const noexcept
{
    return m_impl->directory;
}

std::vector<std::pair<std::size_t, std::size_t>> ModManager::TakeChanges()
{
    auto moved = std::exchange(m_impl->changes, {});
    return std::vector<std::pair<std::size_t, std::size_t>>(moved.begin(), moved.end());
}

const std::vector<InstalledMod>& ModManager::Items() const noexcept
{
    return m_impl->items;
}

std::vector<InstalledMod>& ModManager::Items() noexcept
{
    return m_impl->items;
}

bool ModManager::TakeStartPending()
{
    return m_impl->start_pending && std::exchange(m_impl->start_pending, false);
}

bool ModManager::HasScripts() const
{
    return m_impl->has_scripts;
}

ModManager::~ModManager()
{
    if (!m_impl)
    {
        return;
    }
    UnloadNativeMods();
    if (!m_languages.empty() && m_localization != nullptr)
    {
        (void)m_localization->ApplyLanguage({}, {});
    }
    if (std::ranges::any_of(m_impl->items, [](const auto& item)
                            { return item.enabled && !item.pack.theme.empty(); }))
    {
        (void)runtime::ApplyModThemeUi({});
    }
    if (std::ranges::any_of(m_impl->items, [](const auto& item)
                            { return item.enabled && !item.pack.ui_layout.empty(); }))
    {
        (void)runtime::ApplyWidescreenHUDLayout({});
    }
    if (std::ranges::any_of(m_impl->items, [](const auto& item)
                            { return item.enabled && !item.pack.scaling_rules.empty(); }))
    {
        (void)runtime::data::ApplyModScalingConfigTOML({});
    }
    if (std::ranges::any_of(m_impl->items, [](const auto& item)
                            { return item.enabled && !item.pack.brightmaps.empty(); }))
    {
        (void)ApplyBrightmapRules({});
    }
    if (m_localization != nullptr &&
        std::ranges::any_of(m_impl->items, [](const auto& item)
                            { return item.enabled && !item.pack.localization.empty(); }))
    {
        (void)m_localization->ApplyModCatalog({});
    }
}

namespace
{
void LoadSavedValues(const std::filesystem::path& file, std::map<std::string, std::string>& out)
{
    constexpr std::size_t kMaxValues = 16384;
    for (const auto& line : ReadSelection(file, kMaxValues))
    {
        const auto first = line.find(' ');
        if (first == std::string::npos)
        {
            continue;
        }
        if (const auto split = line.find(' ', first + 1U); split != std::string::npos)
        {
            out[line.substr(0, split)] = line.substr(split + 1U);
        }
    }
}
} // namespace

bool ModManager::Open(const Options& options, const std::filesystem::path& exe_dir,
                      const std::filesystem::path& settings_dir, Settings& settings,
                      LaunchOverrides& overrides)
{
    m_impl->vanilla = options.vanilla;
    m_impl->allow_native_mods =
        (options.allow_native_mods || settings.allow_native_mods) && !options.vanilla;
    m_impl->unrestricted_mods = options.unrestricted_mods && !options.vanilla;
    if (options.vanilla || (options.headless && options.mod_ids.empty()))
    {
        return true;
    }
    if (!options.headless)
    {
        OpenLanguages(exe_dir / "languages", settings_dir);
    }
    if (options.mod_ids.empty() && options.mods_dir.empty() && !settings_dir.empty() &&
        !options.offscreen)
    {
        m_impl->selection = settings_dir / "mods.enabled";
    }
    if (!settings_dir.empty())
    {
        constexpr std::size_t kMaxConsent = 16384;
        m_impl->consent_file = settings_dir / "mods.internals";
        m_impl->values_file = settings_dir / "mods.settings";
        m_impl->storage_dir = settings_dir / "mod-storage";
        if (m_impl->native_cache_dir.empty())
        {
            m_impl->native_cache_dir = settings_dir / "cache" / "native-mods";
        }
        m_impl->consent = ReadSelection(m_impl->consent_file, kMaxConsent);
        LoadSavedValues(m_impl->values_file, m_impl->values);
    }
    Discover(options.mods_dir, exe_dir, settings_dir);
    return Activate(options, settings, overrides);
}

void ModManager::Discover(const std::filesystem::path& override_dir,
                          const std::filesystem::path& exe_dir,
                          const std::filesystem::path& settings_dir)
{
    const auto bundled = platform::BundledModsDir(exe_dir);
    const auto& user_root = settings_dir.empty() ? exe_dir : settings_dir;
    m_impl->directory = override_dir.empty() ? user_root / "mods" : override_dir;
    std::set<std::string> ids;
    const auto discover = [&](const std::filesystem::path& directory)
    {
        for (auto& pack : DiscoverMods(directory, !override_dir.empty()))
        {
            if (ValidDisplayPayload(pack) && ids.insert(pack.id).second)
            {
                m_impl->items.push_back({std::move(pack)});
            }
        }
    };
    discover(m_impl->directory);
    if (override_dir.empty() && bundled != m_impl->directory)
    {
        discover(bundled);
    }
    std::ranges::stable_sort(m_impl->items, {},
                             [](const auto& item) { return item.pack.filename; });
}

bool ModManager::RefreshScripts(const std::function<bool(std::size_t)>& reload)
{
    bool changed = false;
    for (auto& pack : DiscoverMods(m_impl->directory, true))
    {
        auto item = std::ranges::find(m_impl->items, pack.id,
                                      [](const auto& entry) { return entry.pack.id; });
        if (item == m_impl->items.end() || !item->enabled || !item->pack.mod || !pack.mod ||
            pack.manifest_text != item->pack.manifest_text || pack.scripts == item->pack.scripts)
        {
            continue;
        }
        if (!pack.mod->internals.empty() && !m_impl->consent.contains(SelectionKey(pack)))
        {
            core::Log::Warn("mods", "{} reload skipped, changed internals require consent",
                            pack.id);
            continue;
        }
        std::swap(item->pack, pack);
        if (reload(static_cast<std::size_t>(item - m_impl->items.begin())))
        {
            changed = true;
        }
        else
        {
            std::swap(item->pack, pack);
        }
    }
    return changed;
}

bool CommitStagedPack(const std::filesystem::path& temp, const std::filesystem::path& file,
                      bool replacing)
{
    if (replacing)
    {
        std::string replace_err;
        return core::os::ReplaceFileAtomicPlatform(temp, file, &replace_err);
    }
    std::error_code ec;
    std::filesystem::create_hard_link(temp, file, ec);
    return !ec;
}

std::optional<ModPack> StageAndCommitPack(const std::filesystem::path& directory,
                                          const std::filesystem::path& file, std::string_view id,
                                          std::span<const std::uint8_t> bytes, bool replacing,
                                          const std::filesystem::path& selection,
                                          const std::function<bool()>& save_selection)
{
    const auto stage = directory / std::format(".bof3-{}.install", id);
    std::error_code ec;
    if (!core::fs::EnsureParentDir(file) ||
        !std::filesystem::is_directory(core::os::LinkStatus(directory, ec)) ||
        (!replacing && !CanAddMod(directory, id)))
    {
        return std::nullopt;
    }
    std::filesystem::remove_all(stage, ec);
    if (!std::filesystem::create_directory(stage, ec))
    {
        return std::nullopt;
    }
    const auto temp = stage / file.filename();
    auto pack = core::fs::WriteFileAtomic(temp, bytes) ? ReadModFile(temp) : std::nullopt;
    // A previous installation may still be selected on disk. Never reactivate it silently.
    const bool valid =
        pack && pack->id == id && !pack->native.has_value() && ValidDisplayPayload(*pack) &&
        (replacing || !ReadSelection(selection).contains(SelectionKey(*pack)) || save_selection());
    const bool installed = valid && CommitStagedPack(temp, file, replacing);
    std::filesystem::remove(temp, ec);
    std::filesystem::remove(stage, ec);
    if (!installed)
    {
        return std::nullopt;
    }
    return pack;
}

bool ModManager::Install(std::string_view id, std::span<const std::uint8_t> bytes)
{
    if (!CanInstall() || !ValidModID(id) || bytes.empty() || bytes.size() > kArchiveLimit)
    {
        return false;
    }
    const auto existing =
        std::ranges::find(m_impl->items, id, [](const auto& item) { return item.pack.id; });
    const bool replacing = existing != m_impl->items.end();
    const std::filesystem::path old_path =
        replacing ? existing->pack.source_path : std::filesystem::path{};
    const bool replacing_legacy =
        replacing && !runtime::IsPrimaryPackExtension(old_path.extension().string());
    const auto file =
        (replacing && !replacing_legacy)
            ? old_path
            : (m_impl->directory /
               std::format("{}{}", replacing ? std::string(id) : std::format("bof3-{}", id),
                           runtime::kPackExtension));
    auto pack = StageAndCommitPack(m_impl->directory, file, id, bytes, replacing, m_impl->selection,
                                   [this] { return SaveSelection(); });
    if (!pack)
    {
        return false;
    }
    if (replacing && !old_path.empty() && old_path != file)
    {
        std::error_code ec;
        std::filesystem::remove(old_path, ec);
    }
    pack->source_path = file;
    pack->filename = file.filename();
    if (!replacing)
    {
        const auto pos = std::ranges::lower_bound(
            m_impl->items, pack->filename, {}, [](const auto& item) { return item.pack.filename; });
        m_impl->items.insert(pos, InstalledMod{std::move(*pack)});
        return true;
    }
    if (existing->enabled && (!existing->pack.scripts.empty() || !pack->scripts.empty()))
    {
        m_impl->start_pending = true;
    }
    existing->pack = std::move(*pack);
    existing->started = false;
    m_impl->has_scripts = std::ranges::any_of(m_impl->items, [](const auto& mod)
                                              { return mod.enabled && !mod.pack.scripts.empty(); });
    if (!m_impl->selection.empty())
    {
        (void)SaveSelection();
    }
    return true;
}

bool ModManager::Remove(std::string_view id, Settings& settings, LaunchOverrides& overrides)
{
    if (!CanInstall() || !ValidModID(id))
    {
        return false;
    }
    const auto it =
        std::ranges::find(m_impl->items, id, [](const auto& item) { return item.pack.id; });
    if (it != m_impl->items.end())
    {
        if (it->enabled)
        {
            (void)Change(static_cast<std::size_t>(it - m_impl->items.begin()), settings, overrides);
        }
        const auto path = it->pack.source_path;
        std::error_code ec;
        std::filesystem::remove(path, ec);
        m_impl->items.erase(it);
        m_impl->has_scripts =
            std::ranges::any_of(m_impl->items, [](const auto& mod)
                                { return mod.enabled && !mod.pack.scripts.empty(); });
        if (!m_impl->selection.empty())
        {
            (void)SaveSelection();
        }
        return !ec;
    }
    bool removed_any = false;
    std::error_code ec;
    for (const std::string_view ext : {runtime::kPackExtension, runtime::kLegacyPackExtension})
    {
        removed_any =
            std::filesystem::remove(m_impl->directory / std::format("{}{}", id, ext), ec) ||
            removed_any;
        removed_any =
            std::filesystem::remove(m_impl->directory / std::format("bof3-{}{}", id, ext), ec) ||
            removed_any;
    }
    return removed_any;
}

std::set<std::string> ParseOptedOutIDs(const std::set<std::string>& saved)
{
    std::set<std::string> opted_out;
    for (const auto& line : saved)
    {
        if (line.size() > 1U && line.front() == '!')
        {
            const std::string_view opted_id(line.data() + 1U, line.size() - 1U);
            if (ValidModID(opted_id))
            {
                opted_out.emplace(opted_id);
            }
        }
    }
    return opted_out;
}

void PartitionActivationCandidates(const auto& items, const std::set<std::string>& saved,
                                   const std::set<std::string>& opted_out, bool allow_defaults,
                                   std::set<std::string>& requested,
                                   std::vector<std::pair<std::size_t, bool>>& pending,
                                   std::vector<std::size_t>& auto_defaults)
{
    for (std::size_t i = 0; i < items.size(); ++i)
    {
        const auto& pack = items[i].pack;
        const bool explicit_id = requested.erase(pack.id) != 0;
        if (explicit_id || saved.contains(SelectionKey(pack)))
        {
            pending.emplace_back(i, explicit_id);
        }
        else if (allow_defaults && IsDefaultAutoEnableEligible(pack) &&
                 !opted_out.contains(pack.id))
        {
            auto_defaults.push_back(i);
        }
    }
}

namespace
{
template <typename NeedsConsentFn>
void EnqueueReadySlot(std::size_t q, std::span<const std::pair<std::size_t, bool>> pending,
                      const ActivationIndex& index, std::span<const std::uint8_t> remaining,
                      std::vector<std::uint8_t>& in_next_wave, std::vector<std::size_t>& next_wave,
                      NeedsConsentFn&& needs_consent)
{
    if (q != kNoEdge && remaining[q] && !in_next_wave[q] && !needs_consent(pending[q].first) &&
        index.IsQuickReady(pending[q].first))
    {
        in_next_wave[q] = 1U;
        next_wave.push_back(q);
    }
}

template <typename NeedsConsentFn, typename EnableFn>
bool StepActivationWave(const std::vector<InstalledMod>& items, ActivationIndex& index,
                        std::span<const std::pair<std::size_t, bool>> pending,
                        std::span<const std::size_t> pending_slot,
                        std::span<const std::size_t> current_wave,
                        std::vector<std::uint8_t>& remaining,
                        std::vector<std::uint8_t>& in_next_wave,
                        std::vector<std::size_t>& next_wave, NeedsConsentFn&& needs_consent,
                        EnableFn&& enable_item)
{
    bool enabled_any = false;
    next_wave.clear();
    for (const std::size_t p : current_wave)
    {
        if (!remaining[p])
        {
            continue;
        }
        const auto [i, explicit_id] = pending[p];
        if ((explicit_id && index.ConflictsWithActive(items[i].pack)) || needs_consent(i) ||
            !index.CanEnable(i) || !enable_item(i))
        {
            continue;
        }
        remaining[p] = 0U;
        enabled_any = true;
        const bool disabled_any =
            index.OnEnabled(i,
                            [&](std::size_t affected_item)
                            {
                                EnqueueReadySlot(pending_slot[affected_item], pending, index,
                                                 remaining, in_next_wave, next_wave, needs_consent);
                            });
        if (disabled_any)
        {
            for (std::size_t q = 0; q < pending.size(); ++q)
            {
                EnqueueReadySlot(q, pending, index, remaining, in_next_wave, next_wave,
                                 needs_consent);
            }
        }
    }
    return enabled_any;
}

template <typename NeedsConsentFn, typename EnableFn>
std::vector<std::pair<std::size_t, bool>>
RunActivationWaves(const std::vector<InstalledMod>& items, ActivationIndex& index,
                   std::span<const std::pair<std::size_t, bool>> pending,
                   NeedsConsentFn&& needs_consent, EnableFn&& enable_item)
{
    std::vector<std::size_t> pending_slot(items.size(), kNoEdge);
    std::vector<std::size_t> current_wave;
    current_wave.reserve(pending.size());
    for (std::size_t p = 0; p < pending.size(); ++p)
    {
        const std::size_t i = pending[p].first;
        pending_slot[i] = p;
        if (!needs_consent(i) && index.IsQuickReady(i))
        {
            current_wave.push_back(p);
        }
    }
    std::vector<std::uint8_t> remaining(pending.size(), 1U);
    std::vector<std::uint8_t> in_next_wave(pending.size(), 0U);
    std::vector<std::size_t> next_wave;
    while (!current_wave.empty() &&
           StepActivationWave(items, index, pending, pending_slot, current_wave, remaining,
                              in_next_wave, next_wave, needs_consent, enable_item))
    {
        std::ranges::sort(next_wave);
        for (const std::size_t q : next_wave)
        {
            in_next_wave[q] = 0U;
        }
        current_wave.swap(next_wave);
    }
    std::vector<std::pair<std::size_t, bool>> unresolved;
    unresolved.reserve(pending.size());
    for (std::size_t p = 0; p < pending.size(); ++p)
    {
        if (remaining[p])
        {
            unresolved.push_back(pending[p]);
        }
    }
    return unresolved;
}

template <typename EnableFn>
void ActivateAutoDefaultMods(const std::vector<InstalledMod>& items, ActivationIndex& index,
                             std::span<const std::size_t> auto_defaults, EnableFn&& enable_item)
{
    for (const std::size_t i : auto_defaults)
    {
        if (!index.ConflictsWithActive(items[i].pack) && index.CanEnable(i) && enable_item(i))
        {
            index.OnEnabled(i, [](std::size_t) {});
        }
    }
}

template <typename NeedsConsentFn>
void LogUnresolvedFailureReasons(const std::vector<InstalledMod>& items, ActivationIndex& index,
                                 std::span<const std::pair<std::size_t, bool>> unresolved,
                                 NeedsConsentFn&& needs_consent)
{
    for (const auto& [i, explicit_id] : unresolved)
    {
        if (!(explicit_id && index.ConflictsWithActive(items[i].pack)) && !needs_consent(i))
        {
            if (const auto reason = index.DescribeFailure(i))
            {
                core::Log::Warn("mods", "{}", *reason);
            }
        }
    }
}
} // namespace

bool ModManager::Activate(const Options& options, Settings& settings, LaunchOverrides& overrides)
{
    auto requested = std::set<std::string>(options.mod_ids.begin(), options.mod_ids.end());
    const auto saved = ReadSelection(m_impl->selection);
    m_impl->opted_out = ParseOptedOutIDs(saved);
    std::vector<std::pair<std::size_t, bool>> pending;
    std::vector<std::size_t> auto_defaults;
    PartitionActivationCandidates(m_impl->items, saved, m_impl->opted_out, options.mod_ids.empty(),
                                  requested, pending, auto_defaults);
    ActivationIndex index(m_impl->items);
    const auto needs_consent = [this](std::size_t i) { return NeedsConsent(i); };
    const auto enable_item = [this, &settings, &overrides](std::size_t i)
    { return Change(i, settings, overrides); };

    const auto unresolved =
        RunActivationWaves(m_impl->items, index, pending, needs_consent, enable_item);
    ActivateAutoDefaultMods(m_impl->items, index, auto_defaults, enable_item);
    LogUnresolvedFailureReasons(m_impl->items, index, unresolved, needs_consent);
    if (!ReportUnresolved(unresolved))
    {
        return false;
    }
    if (!requested.empty())
    {
        core::Log::Error("mods", "Requested mod unavailable: {}", *requested.begin());
    }
    return requested.empty();
}

bool ModManager::ReportUnresolved(std::span<const std::pair<std::size_t, bool>> pending) const
{
    return std::ranges::all_of(
        pending,
        [this](const auto& entry)
        {
            const auto [i, explicit_id] = entry;
            const auto& pack = m_impl->items[i].pack;
            if (explicit_id && ConflictsWithActive(pack))
            {
                core::Log::Error("mods", "Conflicting theme, video profile or localization: {}",
                                 pack.id);
                return false;
            }
            core::Log::Warn("mods", "Could not enable {}{}", pack.id,
                            NeedsConsent(i) ? ": Game internals need consent under Gameplay > Mods"
                                            : "");
            return !explicit_id;
        });
}

bool ModManager::ConflictsWithActive(const ModPack& pack) const
{
    return std::ranges::any_of(m_impl->items, [&](const auto& other)
                               { return other.enabled && SameSlot(pack, other.pack); });
}

bool ModManager::DependenciesAllow(std::size_t index) const
{
    const auto& target = m_impl->items[index];
    std::vector<modding::Node> nodes;
    for (std::size_t i = 0; i < m_impl->items.size(); ++i)
    {
        const auto& item = m_impl->items[i];
        const bool displaced = !target.enabled && item.enabled && SameSlot(target.pack, item.pack);
        if (item.pack.mod && !displaced && item.enabled != (i == index))
        {
            nodes.push_back({item.pack.id, &*item.pack.mod});
        }
    }
    const auto order = modding::LoadOrder(nodes);
    if (!order)
    {
        core::Log::Warn("mods", "{}", order.error());
    }
    return order.has_value();
}

std::vector<std::size_t> ModManager::LoadOrder() const
{
    std::vector<modding::Node> nodes;
    std::vector<std::size_t> indices;
    for (std::size_t i = 0; i < m_impl->items.size(); ++i)
    {
        const auto& item = m_impl->items[i];
        if (item.enabled && item.pack.mod)
        {
            nodes.push_back({item.pack.id, &*item.pack.mod});
            indices.push_back(i);
        }
    }
    auto order = modding::LoadOrder(nodes).value_or(std::vector<std::size_t>{});
    for (auto& i : order)
    {
        i = indices[i];
    }
    return order;
}

bool ModManager::NeedsConsent(std::size_t index) const
{
    if (index >= m_impl->items.size() ||
        (m_impl->unrestricted_mods && !m_impl->vanilla && !m_impl->hardcore))
    {
        return false;
    }
    const auto& pack = m_impl->items[index].pack;
    return pack.mod && !pack.mod->internals.empty() &&
           !m_impl->consent.contains(SelectionKey(pack));
}

bool ModManager::Consent(std::size_t index)
{
    if (index >= m_impl->items.size())
    {
        return false;
    }
    m_impl->consent.insert(SelectionKey(m_impl->items[index].pack));
    std::string contents;
    for (const auto& key : m_impl->consent)
    {
        contents += key + "\n";
    }
    if (!m_impl->consent_file.empty() && !WriteLines(m_impl->consent_file, contents))
    {
        core::Log::Warn("mods", "Could not save the Game internals consent.");
    }
    return true;
}

int ModManager::SettingValue(std::size_t index, std::size_t setting) const
{
    const auto& pack = m_impl->items.at(index).pack;
    if (!pack.mod || setting >= pack.mod->settings.size())
    {
        return 0;
    }
    const auto& spec = pack.mod->settings[setting];
    const auto found = m_impl->values.find(ValueKey(pack, spec));
    if (found == m_impl->values.end())
    {
        return spec.initial;
    }
    const std::string_view text = found->second;
    if (spec.type == modding::SettingType::Choice)
    {
        const auto choice = std::ranges::find(spec.choices, text);
        return choice == spec.choices.end() ? spec.initial
                                            : static_cast<int>(choice - spec.choices.begin());
    }
    int value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    const bool valid = error == std::errc{} && end == text.data() + text.size() &&
                       value >= spec.min && value <= spec.max;
    return valid ? value : spec.initial;
}

bool ModManager::SetSetting(std::size_t index, std::size_t setting, int value)
{
    if (index >= m_impl->items.size())
    {
        return false;
    }
    const auto& pack = m_impl->items[index].pack;
    if (!pack.mod || setting >= pack.mod->settings.size())
    {
        return false;
    }
    const auto& spec = pack.mod->settings[setting];
    if (!spec.IsValue() || value < spec.min || value > spec.max)
    {
        return false;
    }
    if (SettingValue(index, setting) == value)
    {
        return true;
    }
    if (m_impl->items[index].enabled)
    {
        m_impl->changes.emplace(index, setting);
    }
    m_impl->values[ValueKey(pack, spec)] = spec.type == modding::SettingType::Choice
                                               ? spec.choices[static_cast<std::size_t>(value)]
                                               : std::to_string(value);
    std::string contents;
    for (const auto& [key, stored] : m_impl->values)
    {
        contents += std::format("{} {}\n", key, stored);
    }
    if (!m_impl->values_file.empty() && !WriteLines(m_impl->values_file, contents))
    {
        core::Log::Warn("mods", "Could not save mod settings. Changes apply to this run only.");
    }
    return true;
}

void ModManager::ResetSettings(std::size_t index)
{
    const auto& info = m_impl->items.at(index).pack.mod;
    if (!info)
    {
        return;
    }
    for (std::size_t s = 0; s < info->settings.size(); ++s)
    {
        (void)SetSetting(index, s, info->settings[s].initial);
    }
}

void ModManager::UnloadNativeMods() noexcept
{
    m_impl->native_mods.clear();
}

bool ModManager::LoadNativePlugin(const ModPack& pack)
{
    const bool has_pinned_sha = pack.native->sha256.has_value() || !pack.native->platforms.empty();
    const bool use_pk4 = pack.from_archive && has_pinned_sha && !m_impl->native_cache_dir.empty();
    const modding::NativeModPolicy policy{
        .allow_native_mods = m_impl->allow_native_mods,
        .vanilla = m_impl->vanilla,
        .from_untrusted_pack = pack.from_archive && !has_pinned_sha,
        .hardcore = m_impl->hardcore,
    };
    const runtime::SharedLibraryOps ops{
        .open = &platform::OpenSharedLibrary,
        .find_function = &platform::FindSharedLibraryFunction,
        .close = &platform::CloseSharedLibrary,
    };
    std::string error;
    auto loaded =
        use_pk4 ? modding::LoadedNativeMod::LoadFromPk4(pack.source_path, m_impl->native_cache_dir,
                                                        pack.id, *pack.native, policy, ops, error,
                                                        m_impl->native_hooks)
                : modding::LoadedNativeMod::Load(pack.source_path, pack.id, *pack.native, policy,
                                                 ops, error, m_impl->native_hooks);
    if (!loaded)
    {
        core::Log::Warn("mods", "native mod {} refused: {}", pack.id, error);
        return false;
    }
    core::Log::Info("mods", "loaded native mod {} ({})", pack.id, loaded->PluginName());
    m_impl->native_mods.insert_or_assign(pack.id, std::move(*loaded));
    return true;
}

std::vector<std::filesystem::path> ModManager::SessionMediaPaths() const
{
    return ArchivePaths(m_impl->items, &ModPack::session_media);
}

std::vector<std::filesystem::path> ModManager::TexturePackPaths() const
{
    return ArchivePaths(m_impl->items, &ModPack::textures);
}

namespace
{
std::vector<std::size_t> ActivePayloadOrder(const std::vector<InstalledMod>& items,
                                            const std::vector<std::size_t>& script_order)
{
    std::vector<std::size_t> order;
    order.reserve(items.size());
    for (std::size_t i = 0U; i < items.size(); ++i)
    {
        if (items[i].enabled && !items[i].pack.mod)
        {
            order.push_back(i);
        }
    }
    for (const std::size_t idx : script_order)
    {
        order.push_back(idx);
    }
    return order;
}

bool ApplyLayeredVisualAndLocalization(
    const std::vector<InstalledMod>& items, const std::vector<std::size_t>& order,
    const std::shared_ptr<runtime::IModLocalization>& localization, bool allow_scaling)
{
    const ModPack* active_theme = nullptr;
    const ModPack* active_ui_layout = nullptr;
    const ModPack* active_scaling = nullptr;
    const ModPack* active_brightmaps = nullptr;
    const ModPack* active_loc = nullptr;
    runtime::OutlineFontSet outline_fonts{};
    for (const std::size_t idx : order)
    {
        const auto& pack = items[idx].pack;
        if (!pack.theme.empty())
        {
            active_theme = &pack;
        }
        if (!pack.ui_layout.empty())
        {
            active_ui_layout = &pack;
        }
        if (allow_scaling && !pack.scaling_rules.empty())
        {
            active_scaling = &pack;
        }
        if (!pack.brightmaps.empty())
        {
            active_brightmaps = &pack;
        }
        if (!pack.localization.empty())
        {
            active_loc = &pack;
        }
        if (!pack.font_ui_ttf.empty())
        {
            outline_fonts.regular = pack.font_ui_ttf;
        }
        if (!pack.font_ui_bold_ttf.empty())
        {
            outline_fonts.bold = pack.font_ui_bold_ttf;
        }
    }
    if (!runtime::ApplyModThemeUi(active_theme != nullptr ? std::string_view(active_theme->theme)
                                                          : std::string_view{}))
    {
        return false;
    }
    if (!runtime::ApplyWidescreenHUDLayout(active_ui_layout != nullptr
                                               ? std::string_view(active_ui_layout->ui_layout)
                                               : std::string_view{}))
    {
        return false;
    }
    if (!runtime::data::ApplyModScalingConfigTOML(
            active_scaling != nullptr ? std::string_view(active_scaling->scaling_rules)
                                      : std::string_view{}))
    {
        return false;
    }
    const bool brightmaps_ok =
        active_brightmaps != nullptr
            ? ApplyBrightmapRules(active_brightmaps->brightmaps, active_brightmaps->brightmap_rules,
                                  active_brightmaps->mapping)
            : ApplyBrightmapRules({});
    if (!brightmaps_ok)
    {
        return false;
    }
    if (localization == nullptr)
    {
        return true;
    }
    if (active_loc != nullptr)
    {
        return localization->ApplyModCatalog(active_loc->localization, active_loc->font_hex, {},
                                             outline_fonts);
    }
    const bool cleared = localization->ApplyModCatalog({});
    localization->SetModOutlineFonts(outline_fonts);
    return cleared;
}
} // namespace

bool ModManager::Change(std::size_t index, Settings& settings, LaunchOverrides& overrides)
{
    auto& item = m_impl->items[index];
    const auto& pack = item.pack;
    const bool allow_scaling = !m_impl->vanilla && !m_impl->hardcore;
    if (!item.enabled &&
        ((!allow_scaling && !pack.scaling_rules.empty()) || !ValidDisplayPayload(pack)))
    {
        return false;
    }
    std::vector<std::size_t> displaced;
    if (!item.enabled && HasSlot(pack))
    {
        for (std::size_t i = 0U; i < m_impl->items.size(); ++i)
        {
            if (i != index && m_impl->items[i].enabled && SameSlot(pack, m_impl->items[i].pack))
            {
                m_impl->items[i].enabled = false;
                displaced.push_back(i);
            }
        }
    }
    const bool prev_enabled = item.enabled;
    item.enabled = !prev_enabled;

    const auto order = ActivePayloadOrder(m_impl->items, LoadOrder());
    const ModPack* active_profile = nullptr;
    for (const std::size_t idx : order)
    {
        if (!m_impl->items[idx].pack.profile.empty())
        {
            active_profile = &m_impl->items[idx].pack;
        }
    }
    bool applied_ok =
        ApplyLayeredVisualAndLocalization(m_impl->items, order, m_localization, allow_scaling);
    if (applied_ok)
    {
        m_impl->profile.Disable(settings, overrides);
        if (active_profile != nullptr)
        {
            applied_ok = m_impl->profile.Enable(active_profile->profile, settings, overrides);
        }
    }
    if (applied_ok && item.enabled && pack.native)
    {
        applied_ok = LoadNativePlugin(pack);
    }
    if (!applied_ok)
    {
        item.enabled = prev_enabled;
        for (const std::size_t i : displaced)
        {
            m_impl->items[i].enabled = true;
        }
        const auto rollback_order = ActivePayloadOrder(m_impl->items, LoadOrder());
        (void)ApplyLayeredVisualAndLocalization(m_impl->items, rollback_order, m_localization,
                                                allow_scaling);
        m_impl->profile.Disable(settings, overrides);
        for (const std::size_t idx : rollback_order)
        {
            if (!m_impl->items[idx].pack.profile.empty())
            {
                (void)m_impl->profile.Enable(m_impl->items[idx].pack.profile, settings, overrides);
            }
        }
        return false;
    }

    // Displaced packs keep their callbacks until the new selection has committed.
    const auto refresh = [this](InstalledMod& changed)
    {
        if (!changed.enabled)
        {
            m_impl->native_mods.erase(changed.pack.id);
        }
        changed.started = false;
        m_impl->start_pending = m_impl->start_pending || !changed.pack.scripts.empty();
    };
    refresh(item);
    for (const std::size_t i : displaced)
    {
        refresh(m_impl->items[i]);
    }
    if (item.enabled && displaced.empty())
    {
        m_impl->has_scripts = m_impl->has_scripts || !pack.scripts.empty();
    }
    else
    {
        m_impl->has_scripts =
            std::ranges::any_of(m_impl->items, [](const auto& mod)
                                { return mod.enabled && !mod.pack.scripts.empty(); });
    }
    core::Log::Info("mods", "{} {}", pack.id, item.enabled ? "enabled" : "disabled");
    return true;
}

std::string ModManager::Manifest(bool scripts_only) const
{
    std::string contents;
    for (const auto& item : m_impl->items)
    {
        if (item.enabled && (!scripts_only || !item.pack.scripts.empty()))
        {
            contents += SelectionKey(item.pack) + "\n";
        }
    }
    return contents;
}

std::string_view PackVersionToken(const ModPack& pack) noexcept
{
    if (!pack.version.empty())
    {
        return pack.version;
    }
    if (pack.mod && pack.mod->version)
    {
        return *pack.mod->version;
    }
    return "0";
}

std::string ModManager::ActiveModSetToken() const
{
    const auto order = LoadOrder();
    if (order.empty())
    {
        return {};
    }
    std::string summary;
    std::string payload;
    for (const std::size_t index : order)
    {
        const ModPack& pack = m_impl->items[index].pack;
        if (!summary.empty())
        {
            summary.push_back(',');
        }
        summary += std::format("{}@{}", pack.id, PackVersionToken(pack));
        payload += SelectionKey(pack);
        payload.push_back('\n');
        if (!pack.mod)
        {
            continue;
        }
        for (std::size_t s = 0; s < pack.mod->settings.size(); ++s)
        {
            payload += std::format("{}={}\n", pack.mod->settings[s].key, SettingValue(index, s));
        }
    }
    const std::uint64_t hash = core::hash::Fnv1a64(payload);
    return std::format("{}#{:016x}", summary, hash);
}

bool ModManager::SaveSelection() const
{
    std::string contents = Manifest();
    for (const auto& opted_id : m_impl->opted_out)
    {
        contents += "!" + opted_id + "\n";
    }
    return WriteLines(m_impl->selection, contents);
}

bool ModManager::Toggle(std::size_t index, Settings& settings, LaunchOverrides& overrides)
{
    if (index >= m_impl->items.size() || (!m_impl->items[index].enabled && NeedsConsent(index)) ||
        !DependenciesAllow(index) || !Change(index, settings, overrides))
    {
        return false;
    }
    const auto& item = m_impl->items[index];
    if (IsDefaultAutoEnableEligible(item.pack))
    {
        if (item.enabled)
        {
            m_impl->opted_out.erase(item.pack.id);
        }
        else
        {
            m_impl->opted_out.insert(item.pack.id);
        }
    }
    if (!m_impl->selection.empty() && !SaveSelection())
    {
        core::Log::Warn("mods",
                        "Could not save the selected mods. Changes apply to this run only.");
    }
    return true;
}
} // namespace modding
