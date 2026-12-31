#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace modding
{

template <typename T> class PrototypeBox final
{
public:
    PrototypeBox() : m_value(std::make_unique<T>()) {}

    explicit PrototypeBox(T value) : m_value(std::make_unique<T>(std::move(value))) {}

    PrototypeBox(const PrototypeBox& other)
        : m_value(other.m_value ? std::make_unique<T>(*other.m_value) : std::make_unique<T>())
    {
    }

    PrototypeBox(PrototypeBox&&) noexcept = default;

    PrototypeBox& operator=(const PrototypeBox& other)
    {
        if (this != &other)
        {
            if (other.m_value)
            {
                if (m_value)
                {
                    *m_value = *other.m_value;
                }
                else
                {
                    m_value = std::make_unique<T>(*other.m_value);
                }
            }
            else
            {
                m_value = std::make_unique<T>();
            }
        }
        return *this;
    }

    PrototypeBox& operator=(PrototypeBox&&) noexcept = default;
    ~PrototypeBox() = default;

    [[nodiscard]] T& Get() noexcept { return *m_value; }

    [[nodiscard]] const T& Get() const noexcept { return *m_value; }

    [[nodiscard]] T* operator->() noexcept { return m_value.get(); }

    [[nodiscard]] const T* operator->() const noexcept { return m_value.get(); }

    [[nodiscard]] T& operator*() noexcept { return *m_value; }

    [[nodiscard]] const T& operator*() const noexcept { return *m_value; }

    [[nodiscard]] bool operator==(const PrototypeBox& other) const
    {
        if (m_value == other.m_value)
        {
            return true;
        }
        if (!m_value || !other.m_value)
        {
            return false;
        }
        return *m_value == *other.m_value;
    }

private:
    std::unique_ptr<T> m_value;
};

struct PrototypeValue;
using PrototypeArray = std::vector<PrototypeValue>;
using PrototypeTable = std::map<std::string, PrototypeValue, std::less<>>;

struct PrototypeValue
{
    using Variant = std::variant<std::monostate, bool, std::int64_t, double, std::string,
                                 PrototypeBox<PrototypeArray>, PrototypeBox<PrototypeTable>>;

    Variant data{};

    PrototypeValue() = default;

    explicit PrototypeValue(bool value) : data(value) {}

    explicit PrototypeValue(std::int64_t value) : data(value) {}

    explicit PrototypeValue(double value) : data(value) {}

    explicit PrototypeValue(std::string value) : data(std::move(value)) {}

    explicit PrototypeValue(PrototypeArray value)
        : data(PrototypeBox<PrototypeArray>(std::move(value)))
    {
    }

    explicit PrototypeValue(PrototypeTable value)
        : data(PrototypeBox<PrototypeTable>(std::move(value)))
    {
    }

    [[nodiscard]] bool IsNil() const noexcept
    {
        return std::holds_alternative<std::monostate>(data);
    }

    [[nodiscard]] bool IsBool() const noexcept { return std::holds_alternative<bool>(data); }

    [[nodiscard]] bool IsInt() const noexcept { return std::holds_alternative<std::int64_t>(data); }

    [[nodiscard]] bool IsDouble() const noexcept { return std::holds_alternative<double>(data); }

    [[nodiscard]] bool IsString() const noexcept
    {
        return std::holds_alternative<std::string>(data);
    }

    [[nodiscard]] bool IsArray() const noexcept
    {
        return std::holds_alternative<PrototypeBox<PrototypeArray>>(data);
    }

    [[nodiscard]] bool IsTable() const noexcept
    {
        return std::holds_alternative<PrototypeBox<PrototypeTable>>(data);
    }

    [[nodiscard]] const PrototypeArray* AsArray() const noexcept
    {
        const auto* box = std::get_if<PrototypeBox<PrototypeArray>>(&data);
        return box != nullptr ? &box->Get() : nullptr;
    }

    [[nodiscard]] PrototypeArray* AsArray() noexcept
    {
        auto* box = std::get_if<PrototypeBox<PrototypeArray>>(&data);
        return box != nullptr ? &box->Get() : nullptr;
    }

    [[nodiscard]] const PrototypeTable* AsTable() const noexcept
    {
        const auto* box = std::get_if<PrototypeBox<PrototypeTable>>(&data);
        return box != nullptr ? &box->Get() : nullptr;
    }

    [[nodiscard]] PrototypeTable* AsTable() noexcept
    {
        auto* box = std::get_if<PrototypeBox<PrototypeTable>>(&data);
        return box != nullptr ? &box->Get() : nullptr;
    }

    [[nodiscard]] bool operator==(const PrototypeValue& other) const = default;
};

struct PrototypeEntrySpec
{
    std::string category;
    std::string id;
    PrototypeTable fields;
};

enum class PrototypeChangeKind : std::uint8_t
{
    Created,
    Updated,
    Removed,
    Restored,
};

[[nodiscard]] constexpr std::string_view PrototypeChangeKindName(PrototypeChangeKind kind) noexcept
{
    switch (kind)
    {
    case PrototypeChangeKind::Created:
        return "created";
    case PrototypeChangeKind::Updated:
        return "updated";
    case PrototypeChangeKind::Removed:
        return "removed";
    case PrototypeChangeKind::Restored:
        return "restored";
    }
    return "updated";
}

struct PrototypeChange
{
    PrototypeChangeKind kind = PrototypeChangeKind::Updated;
    std::string category;
    std::string id;
    std::uint64_t generation = 0U;
    const PrototypeTable* fields = nullptr;
};

using PrototypeChangeCallback = std::function<void(const PrototypeChange&)>;
using PrototypeOverflowCallback = std::function<void(std::size_t)>;
using PrototypeValidator = std::function<std::expected<void, std::string>(
    std::string_view category, std::string_view id, const PrototypeTable& fields)>;

class PrototypeGraph final
{
public:
    using CategoryMap = std::map<std::string, PrototypeTable, std::less<>>;
    using StoreMap = std::map<std::string, CategoryMap, std::less<>>;
    using TombstoneMap = std::map<std::string, std::set<std::string, std::less<>>, std::less<>>;

    struct Snapshot
    {
        StoreMap entries;
        StoreMap base;
        TombstoneMap tombstones;
        std::uint64_t generation = 0U;
    };

    PrototypeGraph() = default;
    ~PrototypeGraph() = default;
    PrototypeGraph(const PrototypeGraph& other);
    PrototypeGraph& operator=(const PrototypeGraph& other);
    PrototypeGraph(PrototypeGraph&& other) noexcept = default;
    PrototypeGraph& operator=(PrototypeGraph&& other) noexcept = default;

    static void DeepMerge(PrototypeTable& target, const PrototypeTable& delta);

    std::expected<void, std::string> Extend(std::span<const PrototypeEntrySpec> entries);
    std::expected<bool, std::string> Upsert(std::string_view category, std::string_view id,
                                            const PrototypeTable& fields);
    std::expected<bool, std::string> Patch(std::string_view category, std::string_view id,
                                           const PrototypeTable& delta, bool allow_create = false);
    bool Remove(std::string_view category, std::string_view id, bool tombstone_if_absent = false);
    bool Restore(std::string_view category, std::string_view id);

    [[nodiscard]] const PrototypeTable* Get(std::string_view category,
                                            std::string_view id) const noexcept;
    [[nodiscard]] bool Contains(std::string_view category, std::string_view id) const noexcept;
    [[nodiscard]] bool IsTombstoned(std::string_view category, std::string_view id) const noexcept;
    [[nodiscard]] std::vector<std::string> Ids(std::string_view category) const;
    [[nodiscard]] std::vector<std::string> Categories() const;
    [[nodiscard]] std::size_t Count(std::string_view category = {}) const noexcept;

    [[nodiscard]] std::uint64_t Generation() const noexcept { return m_generation; }

    [[nodiscard]] std::size_t DroppedNotifications() const noexcept
    {
        return m_dropped_notifications;
    }

    void SetOverflowCallback(PrototypeOverflowCallback callback);

    void SeedBase(std::string_view category, std::string_view id, PrototypeTable fields);
    void CaptureBaseSnapshot();
    void Clear();

    void SetValidator(PrototypeValidator validator);
    [[nodiscard]] std::uint64_t Subscribe(PrototypeChangeCallback callback);
    bool Unsubscribe(std::uint64_t handle);

    [[nodiscard]] Snapshot TakeSnapshot() const;
    void RestoreSnapshot(Snapshot snapshot);

    [[nodiscard]] std::string ComputeCanonicalSha256() const;
    [[nodiscard]] std::vector<std::uint8_t> SerializeLiveDiff() const;
    std::expected<void, std::string> ApplyLiveDiff(std::span<const std::uint8_t> blob);

    template <typename Visitor> void VisitAll(Visitor&& visit) const
    {
        for (const auto& [category, domain] : m_entries)
        {
            for (const auto& [id, fields] : domain)
            {
                visit(std::string_view(category), std::string_view(id), fields);
            }
        }
    }

private:
    struct Listener
    {
        std::uint64_t handle = 0U;
        PrototypeChangeCallback callback;
    };

    void Notify(PrototypeChangeKind kind, std::string_view category, std::string_view id,
                const PrototypeTable* fields);
    void PruneEmptyCategory(std::string_view category);
    void EraseTombstone(std::string_view category, std::string_view id);
    [[nodiscard]] std::expected<void, std::string>
    Validate(std::string_view category, std::string_view id, const PrototypeTable& fields) const;

    StoreMap m_entries;
    StoreMap m_base;
    TombstoneMap m_tombstones;
    std::uint64_t m_generation = 0U;
    PrototypeValidator m_validator;
    std::vector<Listener> m_listeners;
    std::uint64_t m_next_listener = 1U;
    unsigned m_notify_depth = 0U;
    std::size_t m_dropped_notifications = 0U;
    PrototypeOverflowCallback m_overflow_callback;
};

} // namespace modding
