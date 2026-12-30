#include "engine/modding/script/prototype_graph.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace modding
{
namespace
{
constexpr unsigned kMaxNotifyDepth = 8U;
} // namespace

PrototypeGraph::PrototypeGraph(const PrototypeGraph& other)
    : m_entries(other.m_entries), m_base(other.m_base), m_tombstones(other.m_tombstones),
      m_generation(other.m_generation)
{
}

PrototypeGraph& PrototypeGraph::operator=(const PrototypeGraph& other)
{
    if (this != &other)
    {
        m_entries = other.m_entries;
        m_base = other.m_base;
        m_tombstones = other.m_tombstones;
        m_generation = other.m_generation;
    }
    return *this;
}

void PrototypeGraph::DeepMerge(PrototypeTable& target, const PrototypeTable& delta)
{
    for (const auto& [key, value] : delta)
    {
        if (value.IsNil())
        {
            target.erase(key);
            continue;
        }
        if (const PrototypeTable* delta_tbl = value.AsTable(); delta_tbl != nullptr)
        {
            if (const auto existing = target.find(key); existing != target.end())
            {
                if (PrototypeTable* existing_tbl = existing->second.AsTable();
                    existing_tbl != nullptr)
                {
                    DeepMerge(*existing_tbl, *delta_tbl);
                    continue;
                }
            }
            PrototypeTable fresh;
            DeepMerge(fresh, *delta_tbl);
            target[key] = PrototypeValue(std::move(fresh));
            continue;
        }
        target[key] = value;
    }
}

std::expected<void, std::string> PrototypeGraph::Validate(std::string_view category,
                                                          std::string_view id,
                                                          const PrototypeTable& fields) const
{
    if (category.empty())
    {
        return std::unexpected("prototype category cannot be empty");
    }
    if (id.empty())
    {
        return std::unexpected("prototype id cannot be empty");
    }
    if (m_validator)
    {
        return m_validator(category, id, fields);
    }
    return {};
}

std::expected<void, std::string> PrototypeGraph::Extend(std::span<const PrototypeEntrySpec> entries)
{
    if (entries.empty())
    {
        return {};
    }

    struct Prepared
    {
        std::string category;
        std::string id;
        PrototypeTable merged;
        bool existed = false;
    };

    // Stage into a working overlay so multi-entry batches are 100% atomic on validation failure.
    StoreMap staged = m_entries;
    std::vector<Prepared> prepared;
    prepared.reserve(entries.size());

    for (const PrototypeEntrySpec& spec : entries)
    {
        if (spec.category.empty())
        {
            return std::unexpected("prototype category cannot be empty");
        }
        if (spec.id.empty())
        {
            return std::unexpected("prototype id cannot be empty");
        }
        auto& domain = staged[spec.category];
        const auto existing = domain.find(spec.id);
        const bool existed = existing != domain.end();
        PrototypeTable next = existed ? existing->second : PrototypeTable{};
        DeepMerge(next, spec.fields);
        if (auto ok = Validate(spec.category, spec.id, next); !ok)
        {
            return std::unexpected(std::move(ok.error()));
        }
        domain[spec.id] = next;
        prepared.push_back(Prepared{
            .category = spec.category,
            .id = spec.id,
            .merged = std::move(next),
            .existed = existed,
        });
    }

    m_entries = std::move(staged);
    for (const Prepared& item : prepared)
    {
        EraseTombstone(item.category, item.id);
    }
    ++m_generation;
    for (const Prepared& item : prepared)
    {
        const PrototypeTable* live = Get(item.category, item.id);
        Notify(item.existed ? PrototypeChangeKind::Updated : PrototypeChangeKind::Created,
               item.category, item.id, live);
    }
    return {};
}

std::expected<bool, std::string>
PrototypeGraph::Upsert(std::string_view category, std::string_view id, const PrototypeTable& fields)
{
    if (category.empty())
    {
        return std::unexpected("prototype category cannot be empty");
    }
    if (id.empty())
    {
        return std::unexpected("prototype id cannot be empty");
    }
    const PrototypeTable* existing = Get(category, id);
    const bool existed = existing != nullptr;
    PrototypeTable next = existed ? *existing : PrototypeTable{};
    DeepMerge(next, fields);
    if (auto ok = Validate(category, id, next); !ok)
    {
        return std::unexpected(std::move(ok.error()));
    }
    auto& slot = m_entries[std::string(category)][std::string(id)];
    slot = std::move(next);
    EraseTombstone(category, id);
    ++m_generation;
    Notify(existed ? PrototypeChangeKind::Updated : PrototypeChangeKind::Created, category, id,
           &slot);
    return !existed;
}

std::expected<bool, std::string> PrototypeGraph::Patch(std::string_view category,
                                                       std::string_view id,
                                                       const PrototypeTable& delta,
                                                       bool allow_create)
{
    if (category.empty())
    {
        return std::unexpected("prototype category cannot be empty");
    }
    if (id.empty())
    {
        return std::unexpected("prototype id cannot be empty");
    }
    if (IsTombstoned(category, id))
    {
        return false;
    }
    const PrototypeTable* existing = Get(category, id);
    if (existing == nullptr && !allow_create)
    {
        return false;
    }
    PrototypeTable next = existing != nullptr ? *existing : PrototypeTable{};
    DeepMerge(next, delta);
    if (auto ok = Validate(category, id, next); !ok)
    {
        return std::unexpected(std::move(ok.error()));
    }
    const bool created = (existing == nullptr);
    auto& slot = m_entries[std::string(category)][std::string(id)];
    slot = std::move(next);
    ++m_generation;
    Notify(created ? PrototypeChangeKind::Created : PrototypeChangeKind::Updated, category, id,
           &slot);
    return true;
}

bool PrototypeGraph::Remove(std::string_view category, std::string_view id,
                            bool tombstone_if_absent)
{
    if (category.empty() || id.empty())
    {
        return false;
    }
    bool existed = false;
    if (const auto dom_it = m_entries.find(category); dom_it != m_entries.end())
    {
        if (const auto it = dom_it->second.find(id); it != dom_it->second.end())
        {
            dom_it->second.erase(it);
            existed = true;
            PruneEmptyCategory(category);
        }
    }
    if (!existed && (!tombstone_if_absent || IsTombstoned(category, id)))
    {
        return false;
    }
    m_tombstones[std::string(category)].emplace(id);
    ++m_generation;
    Notify(PrototypeChangeKind::Removed, category, id, nullptr);
    return true;
}

bool PrototypeGraph::Restore(std::string_view category, std::string_view id)
{
    if (category.empty() || id.empty())
    {
        return false;
    }
    const auto base_dom = m_base.find(category);
    if (base_dom != m_base.end())
    {
        if (const auto base_it = base_dom->second.find(id); base_it != base_dom->second.end())
        {
            auto& slot = m_entries[std::string(category)][std::string(id)];
            slot = base_it->second;
            EraseTombstone(category, id);
            ++m_generation;
            Notify(PrototypeChangeKind::Restored, category, id, &slot);
            return true;
        }
    }
    bool changed = false;
    if (const auto dom_it = m_entries.find(category); dom_it != m_entries.end())
    {
        if (const auto it = dom_it->second.find(id); it != dom_it->second.end())
        {
            dom_it->second.erase(it);
            PruneEmptyCategory(category);
            changed = true;
        }
    }
    if (IsTombstoned(category, id))
    {
        EraseTombstone(category, id);
        changed = true;
    }
    if (!changed)
    {
        return false;
    }
    ++m_generation;
    Notify(PrototypeChangeKind::Restored, category, id, nullptr);
    return true;
}

const PrototypeTable* PrototypeGraph::Get(std::string_view category,
                                          std::string_view id) const noexcept
{
    const auto dom_it = m_entries.find(category);
    if (dom_it == m_entries.end())
    {
        return nullptr;
    }
    const auto it = dom_it->second.find(id);
    return it == dom_it->second.end() ? nullptr : &it->second;
}

bool PrototypeGraph::Contains(std::string_view category, std::string_view id) const noexcept
{
    return Get(category, id) != nullptr;
}

bool PrototypeGraph::IsTombstoned(std::string_view category, std::string_view id) const noexcept
{
    const auto dom_it = m_tombstones.find(category);
    return dom_it != m_tombstones.end() && dom_it->second.contains(id);
}

std::vector<std::string> PrototypeGraph::Ids(std::string_view category) const
{
    std::vector<std::string> out;
    const auto dom_it = m_entries.find(category);
    if (dom_it == m_entries.end())
    {
        return out;
    }
    out.reserve(dom_it->second.size());
    for (const auto& [id, _] : dom_it->second)
    {
        out.push_back(id);
    }
    return out;
}

std::vector<std::string> PrototypeGraph::Categories() const
{
    std::vector<std::string> out;
    out.reserve(m_entries.size());
    for (const auto& [category, domain] : m_entries)
    {
        if (!domain.empty())
        {
            out.push_back(category);
        }
    }
    return out;
}

std::size_t PrototypeGraph::Count(std::string_view category) const noexcept
{
    if (!category.empty())
    {
        const auto dom_it = m_entries.find(category);
        return dom_it == m_entries.end() ? 0U : dom_it->second.size();
    }
    std::size_t total = 0U;
    for (const auto& [_, domain] : m_entries)
    {
        total += domain.size();
    }
    return total;
}

void PrototypeGraph::SeedBase(std::string_view category, std::string_view id, PrototypeTable fields)
{
    if (category.empty() || id.empty())
    {
        return;
    }
    m_base[std::string(category)][std::string(id)] = fields;
    m_entries[std::string(category)][std::string(id)] = std::move(fields);
    EraseTombstone(category, id);
}

void PrototypeGraph::CaptureBaseSnapshot()
{
    m_base = m_entries;
}

void PrototypeGraph::Clear()
{
    m_entries.clear();
    m_base.clear();
    m_tombstones.clear();
    m_generation = 0U;
}

void PrototypeGraph::SetValidator(PrototypeValidator validator)
{
    m_validator = std::move(validator);
}

std::uint64_t PrototypeGraph::Subscribe(PrototypeChangeCallback callback)
{
    if (!callback)
    {
        return 0U;
    }
    const std::uint64_t handle = m_next_listener++;
    m_listeners.push_back(Listener{.handle = handle, .callback = std::move(callback)});
    return handle;
}

bool PrototypeGraph::Unsubscribe(std::uint64_t handle)
{
    const auto erased = std::erase_if(m_listeners, [handle](const Listener& item)
                                      { return item.handle == handle; });
    return erased > 0U;
}

PrototypeGraph::Snapshot PrototypeGraph::TakeSnapshot() const
{
    return Snapshot{
        .entries = m_entries,
        .base = m_base,
        .tombstones = m_tombstones,
        .generation = m_generation,
    };
}

void PrototypeGraph::RestoreSnapshot(Snapshot snapshot)
{
    m_entries = std::move(snapshot.entries);
    m_base = std::move(snapshot.base);
    m_tombstones = std::move(snapshot.tombstones);
    m_generation = snapshot.generation;
}

void PrototypeGraph::Notify(PrototypeChangeKind kind, std::string_view category,
                            std::string_view id, const PrototypeTable* fields)
{
    if (m_listeners.empty() || m_notify_depth >= kMaxNotifyDepth)
    {
        return;
    }
    const PrototypeChange change{
        .kind = kind,
        .category = std::string(category),
        .id = std::string(id),
        .generation = m_generation,
        .fields = fields,
    };
    const std::vector<Listener> snapshot = m_listeners;
    ++m_notify_depth;
    for (const Listener& listener : snapshot)
    {
        if (listener.callback)
        {
            listener.callback(change);
        }
    }
    --m_notify_depth;
}

void PrototypeGraph::PruneEmptyCategory(std::string_view category)
{
    if (const auto it = m_entries.find(category); it != m_entries.end() && it->second.empty())
    {
        m_entries.erase(it);
    }
}

void PrototypeGraph::EraseTombstone(std::string_view category, std::string_view id)
{
    const auto dom_it = m_tombstones.find(category);
    if (dom_it == m_tombstones.end())
    {
        return;
    }
    if (const auto it = dom_it->second.find(id); it != dom_it->second.end())
    {
        dom_it->second.erase(it);
    }
    if (dom_it->second.empty())
    {
        m_tombstones.erase(dom_it);
    }
}

} // namespace modding
