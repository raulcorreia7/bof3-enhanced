#include "game/extended_state.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace bof3
{
namespace
{

constexpr std::uint32_t kMaxCodecItems = 1048576U;
constexpr std::uint32_t kMaxCodecStringBytes = 65536U;

void AppendU16(std::vector<std::uint8_t>& out, std::uint16_t v)
{
    out.push_back(static_cast<std::uint8_t>(v & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((v >> 8U) & 0xFFU));
}

void AppendU32(std::vector<std::uint8_t>& out, std::uint32_t v)
{
    for (unsigned shift = 0U; shift < 32U; shift += 8U)
    {
        out.push_back(static_cast<std::uint8_t>((v >> shift) & 0xFFU));
    }
}

void AppendU64(std::vector<std::uint8_t>& out, std::uint64_t v)
{
    for (unsigned shift = 0U; shift < 64U; shift += 8U)
    {
        out.push_back(static_cast<std::uint8_t>((v >> shift) & 0xFFU));
    }
}

void AppendI64(std::vector<std::uint8_t>& out, std::int64_t v)
{
    AppendU64(out, static_cast<std::uint64_t>(v));
}

void AppendF64(std::vector<std::uint8_t>& out, double v)
{
    std::uint64_t bits = 0U;
    std::memcpy(&bits, &v, sizeof(bits));
    AppendU64(out, bits);
}

void AppendString(std::vector<std::uint8_t>& out, std::string_view s)
{
    const auto len = static_cast<std::uint32_t>(s.size());
    AppendU32(out, len);
    const auto* ptr = reinterpret_cast<const std::uint8_t*>(s.data());
    out.insert(out.end(), ptr, ptr + len);
}

class Reader
{
public:
    explicit Reader(std::span<const std::uint8_t> bytes) noexcept : m_bytes(bytes) {}

    [[nodiscard]] bool ReadU8(std::uint8_t& out) noexcept
    {
        if (Remaining() < 1U)
        {
            return false;
        }
        out = m_bytes[m_pos++];
        return true;
    }

    [[nodiscard]] bool ReadU16(std::uint16_t& out) noexcept
    {
        if (Remaining() < 2U)
        {
            return false;
        }
        out = static_cast<std::uint16_t>(static_cast<std::uint16_t>(m_bytes[m_pos]) |
                                         (static_cast<std::uint16_t>(m_bytes[m_pos + 1U]) << 8U));
        m_pos += 2U;
        return true;
    }

    [[nodiscard]] bool ReadU32(std::uint32_t& out) noexcept
    {
        if (Remaining() < 4U)
        {
            return false;
        }
        std::uint32_t v = 0U;
        for (unsigned i = 0U; i < 4U; ++i)
        {
            v |= static_cast<std::uint32_t>(m_bytes[m_pos + i]) << (i * 8U);
        }
        m_pos += 4U;
        out = v;
        return true;
    }

    [[nodiscard]] bool ReadU64(std::uint64_t& out) noexcept
    {
        if (Remaining() < 8U)
        {
            return false;
        }
        std::uint64_t v = 0U;
        for (unsigned i = 0U; i < 8U; ++i)
        {
            v |= static_cast<std::uint64_t>(m_bytes[m_pos + i]) << (i * 8U);
        }
        m_pos += 8U;
        out = v;
        return true;
    }

    [[nodiscard]] bool ReadI64(std::int64_t& out) noexcept
    {
        std::uint64_t v = 0U;
        if (!ReadU64(v))
        {
            return false;
        }
        out = static_cast<std::int64_t>(v);
        return true;
    }

    [[nodiscard]] bool ReadF64(double& out) noexcept
    {
        std::uint64_t bits = 0U;
        if (!ReadU64(bits))
        {
            return false;
        }
        std::memcpy(&out, &bits, sizeof(out));
        return std::isfinite(out);
    }

    [[nodiscard]] bool ReadString(std::string& out)
    {
        std::uint32_t len = 0U;
        if (!ReadU32(len) || len > kMaxCodecStringBytes || len > Remaining())
        {
            return false;
        }
        out.assign(reinterpret_cast<const char*>(m_bytes.data() + m_pos), len);
        m_pos += len;
        return true;
    }

    [[nodiscard]] std::size_t Remaining() const noexcept { return m_bytes.size() - m_pos; }

private:
    std::span<const std::uint8_t> m_bytes;
    std::size_t m_pos = 0U;
};

[[nodiscard]] std::int64_t ClampFiniteToI64(double value) noexcept
{
    if (!std::isfinite(value))
    {
        return 0;
    }
    constexpr double kMax = static_cast<double>(std::numeric_limits<std::int64_t>::max());
    constexpr double kMin = static_cast<double>(std::numeric_limits<std::int64_t>::min());
    if (value >= kMax)
    {
        return std::numeric_limits<std::int64_t>::max();
    }
    if (value <= kMin)
    {
        return std::numeric_limits<std::int64_t>::min();
    }
    return static_cast<std::int64_t>(value);
}

[[nodiscard]] std::int64_t ScaleMultFlat(std::int64_t base, double mult, std::int64_t flat) noexcept
{
    const double scaled = (static_cast<double>(base) * (std::isfinite(mult) ? mult : 1.0)) +
                          static_cast<double>(flat);
    return ClampFiniteToI64(scaled);
}

[[nodiscard]] auto LowerCount(std::vector<ExtendedCountEntry>& list, std::uint32_t id) noexcept
{
    return std::lower_bound(list.begin(), list.end(), id,
                            [](const ExtendedCountEntry& e, std::uint32_t key)
                            { return e.id < key; });
}

[[nodiscard]] auto LowerCountConst(const std::vector<ExtendedCountEntry>& list,
                                   std::uint32_t id) noexcept
{
    return std::lower_bound(list.begin(), list.end(), id,
                            [](const ExtendedCountEntry& e, std::uint32_t key)
                            { return e.id < key; });
}

[[nodiscard]] std::int64_t GetSortedCount(const std::vector<ExtendedCountEntry>& list,
                                          std::uint32_t id) noexcept
{
    const auto it = LowerCountConst(list, id);
    return (it != list.end() && it->id == id) ? it->count : 0;
}

void SetSortedCount(std::vector<ExtendedCountEntry>& list, std::uint32_t id, std::int64_t count)
{
    const auto it = LowerCount(list, id);
    if (count == 0)
    {
        if (it != list.end() && it->id == id)
        {
            list.erase(it);
        }
        return;
    }
    if (it != list.end() && it->id == id)
    {
        it->count = count;
    }
    else
    {
        list.insert(it, ExtendedCountEntry{id, count});
    }
}

void SerializeStatScale(std::vector<std::uint8_t>& out, const StatScale& s)
{
    AppendF64(out, s.mult);
    AppendI64(out, s.flat);
    AppendI64(out, s.cap);
}

[[nodiscard]] bool DeserializeStatScale(Reader& r, StatScale& s) noexcept
{
    return r.ReadF64(s.mult) && r.ReadI64(s.flat) && r.ReadI64(s.cap);
}

void SerializeScaleSpec(std::vector<std::uint8_t>& out, const EnemyScaleSpec& s)
{
    SerializeStatScale(out, s.level);
    SerializeStatScale(out, s.hp);
    SerializeStatScale(out, s.ap);
    SerializeStatScale(out, s.power);
    SerializeStatScale(out, s.defense);
    SerializeStatScale(out, s.agility);
    SerializeStatScale(out, s.intelligence);
    AppendF64(out, s.phys_out_mult);
    AppendF64(out, s.phys_in_mult);
    AppendF64(out, s.mag_out_mult);
    AppendF64(out, s.mag_in_mult);
    AppendF64(out, s.ability_power_mult);
    AppendF64(out, s.ap_cost_mult);
    for (const std::int16_t res : s.resistance_overrides)
    {
        AppendU16(out, static_cast<std::uint16_t>(res));
    }
    AppendU16(out, static_cast<std::uint16_t>(s.hit_rate_delta));
    AppendU16(out, static_cast<std::uint16_t>(s.evasion_rate_delta));
    AppendU16(out, static_cast<std::uint16_t>(s.crit_rate_delta));
    AppendU16(out, static_cast<std::uint16_t>(s.counter_rate_delta));
    AppendU32(out, static_cast<std::uint32_t>(s.phase_override));
    AppendF64(out, s.exp_mult);
    AppendF64(out, s.zenny_mult);
    AppendI64(out, s.exp_flat);
    AppendI64(out, s.zenny_flat);
    AppendU32(out, static_cast<std::uint32_t>(s.drop_item_id));
    AppendU32(out, static_cast<std::uint32_t>(s.drop_rate));
    AppendU32(out, static_cast<std::uint32_t>(s.steal_item_id));
    AppendU32(out, static_cast<std::uint32_t>(s.steal_rate));
}

[[nodiscard]] bool DeserializeScaleSpec(Reader& r, EnemyScaleSpec& s) noexcept
{
    if (!DeserializeStatScale(r, s.level) || !DeserializeStatScale(r, s.hp) ||
        !DeserializeStatScale(r, s.ap) || !DeserializeStatScale(r, s.power) ||
        !DeserializeStatScale(r, s.defense) || !DeserializeStatScale(r, s.agility) ||
        !DeserializeStatScale(r, s.intelligence))
    {
        return false;
    }
    if (!r.ReadF64(s.phys_out_mult) || !r.ReadF64(s.phys_in_mult) || !r.ReadF64(s.mag_out_mult) ||
        !r.ReadF64(s.mag_in_mult) || !r.ReadF64(s.ability_power_mult) || !r.ReadF64(s.ap_cost_mult))
    {
        return false;
    }
    for (std::int16_t& res : s.resistance_overrides)
    {
        std::uint16_t v = 0U;
        if (!r.ReadU16(v))
        {
            return false;
        }
        res = static_cast<std::int16_t>(v);
    }
    std::uint16_t u16 = 0U;
    std::uint32_t u32 = 0U;
    if (!r.ReadU16(u16))
    {
        return false;
    }
    s.hit_rate_delta = static_cast<std::int16_t>(u16);
    if (!r.ReadU16(u16))
    {
        return false;
    }
    s.evasion_rate_delta = static_cast<std::int16_t>(u16);
    if (!r.ReadU16(u16))
    {
        return false;
    }
    s.crit_rate_delta = static_cast<std::int16_t>(u16);
    if (!r.ReadU16(u16))
    {
        return false;
    }
    s.counter_rate_delta = static_cast<std::int16_t>(u16);
    if (!r.ReadU32(u32))
    {
        return false;
    }
    s.phase_override = static_cast<std::int32_t>(u32);
    if (!r.ReadF64(s.exp_mult) || !r.ReadF64(s.zenny_mult) || !r.ReadI64(s.exp_flat) ||
        !r.ReadI64(s.zenny_flat))
    {
        return false;
    }
    if (!r.ReadU32(u32))
    {
        return false;
    }
    s.drop_item_id = static_cast<std::int32_t>(u32);
    if (!r.ReadU32(u32))
    {
        return false;
    }
    s.drop_rate = static_cast<std::int32_t>(u32);
    if (!r.ReadU32(u32))
    {
        return false;
    }
    s.steal_item_id = static_cast<std::int32_t>(u32);
    if (!r.ReadU32(u32))
    {
        return false;
    }
    s.steal_rate = static_cast<std::int32_t>(u32);
    return true;
}

} // namespace

double ExtendedStats::GetAttr(std::string_view key, double fallback) const noexcept
{
    for (const ExtendedAttr& attr : attrs)
    {
        if (attr.key == key)
        {
            return attr.value;
        }
    }
    return fallback;
}

void ExtendedStats::SetAttr(std::string_view key, double value)
{
    for (ExtendedAttr& attr : attrs)
    {
        if (attr.key == key)
        {
            attr.value = value;
            return;
        }
    }
    attrs.push_back(ExtendedAttr{std::string(key), value});
}

bool ExtendedStats::RemoveAttr(std::string_view key) noexcept
{
    const auto it = std::find_if(attrs.begin(), attrs.end(),
                                 [key](const ExtendedAttr& a) { return a.key == key; });
    if (it == attrs.end())
    {
        return false;
    }
    attrs.erase(it);
    return true;
}

std::int64_t ApplyStatScale(std::int64_t base, const StatScale& scale) noexcept
{
    std::int64_t value = ScaleMultFlat(base, scale.mult, scale.flat);
    if (value < 0)
    {
        value = 0;
    }
    if (scale.cap > 0 && value > scale.cap)
    {
        value = scale.cap;
    }
    return value;
}

void ExtendedState::Clear() noexcept
{
    m_entities.clear();
    m_ability_counts.clear();
    m_inventory_counts.clear();
    m_has_global_enemy_scale = false;
    m_global_enemy_scale = {};
    m_enemy_scales.clear();
    m_pending_spawns.clear();
}

void ExtendedState::Reserve(std::size_t entities, std::size_t abilities, std::size_t inventory,
                            std::size_t enemy_scales, std::size_t spawns)
{
    m_entities.reserve(entities);
    m_ability_counts.reserve(abilities);
    m_inventory_counts.reserve(inventory);
    m_enemy_scales.reserve(enemy_scales);
    m_pending_spawns.reserve(spawns);
}

const ExtendedEntity* ExtendedState::FindEntity(std::string_view id) const noexcept
{
    const auto it =
        std::lower_bound(m_entities.begin(), m_entities.end(), id,
                         [](const ExtendedEntity& e, std::string_view key) { return e.id < key; });
    return (it != m_entities.end() && it->id == id) ? &(*it) : nullptr;
}

ExtendedEntity* ExtendedState::FindEntity(std::string_view id) noexcept
{
    const auto it =
        std::lower_bound(m_entities.begin(), m_entities.end(), id,
                         [](const ExtendedEntity& e, std::string_view key) { return e.id < key; });
    return (it != m_entities.end() && it->id == id) ? &(*it) : nullptr;
}

ExtendedEntity& ExtendedState::UpsertEntity(std::string_view id, std::string_view kind)
{
    const auto it =
        std::lower_bound(m_entities.begin(), m_entities.end(), id,
                         [](const ExtendedEntity& e, std::string_view key) { return e.id < key; });
    if (it != m_entities.end() && it->id == id)
    {
        if (!kind.empty())
        {
            it->kind.assign(kind);
        }
        return *it;
    }
    ExtendedEntity entry;
    entry.id.assign(id);
    entry.kind.assign(kind);
    return *m_entities.insert(it, std::move(entry));
}

bool ExtendedState::RemoveEntity(std::string_view id) noexcept
{
    const auto it =
        std::lower_bound(m_entities.begin(), m_entities.end(), id,
                         [](const ExtendedEntity& e, std::string_view key) { return e.id < key; });
    if (it == m_entities.end() || it->id != id)
    {
        return false;
    }
    m_entities.erase(it);
    return true;
}

std::int64_t ExtendedState::GetAbilityCount(std::uint32_t ability_id) const noexcept
{
    return GetSortedCount(m_ability_counts, ability_id);
}

void ExtendedState::SetAbilityCount(std::uint32_t ability_id, std::int64_t count)
{
    SetSortedCount(m_ability_counts, ability_id, count);
}

std::int64_t ExtendedState::GetInventoryCount(std::uint32_t item_id) const noexcept
{
    return GetSortedCount(m_inventory_counts, item_id);
}

void ExtendedState::SetInventoryCount(std::uint32_t item_id, std::int64_t count)
{
    SetSortedCount(m_inventory_counts, item_id, count);
}

void ExtendedState::SetGlobalEnemyScale(const EnemyScaleSpec& spec) noexcept
{
    m_has_global_enemy_scale = true;
    m_global_enemy_scale = spec;
}

void ExtendedState::ClearGlobalEnemyScale() noexcept
{
    m_has_global_enemy_scale = false;
    m_global_enemy_scale = {};
}

void ExtendedState::SetEnemyScale(std::uint32_t enemy_id, const EnemyScaleSpec& spec)
{
    const auto it = std::lower_bound(m_enemy_scales.begin(), m_enemy_scales.end(), enemy_id,
                                     [](const EnemyScaleEntry& e, std::uint32_t key)
                                     { return e.enemy_id < key; });
    if (it != m_enemy_scales.end() && it->enemy_id == enemy_id)
    {
        it->spec = spec;
    }
    else
    {
        m_enemy_scales.insert(it, EnemyScaleEntry{enemy_id, spec});
    }
}

bool ExtendedState::ClearEnemyScale(std::uint32_t enemy_id) noexcept
{
    const auto it = std::lower_bound(m_enemy_scales.begin(), m_enemy_scales.end(), enemy_id,
                                     [](const EnemyScaleEntry& e, std::uint32_t key)
                                     { return e.enemy_id < key; });
    if (it == m_enemy_scales.end() || it->enemy_id != enemy_id)
    {
        return false;
    }
    m_enemy_scales.erase(it);
    return true;
}

void ExtendedState::ClearAllEnemyScales() noexcept
{
    ClearGlobalEnemyScale();
    m_enemy_scales.clear();
}

const EnemyScaleSpec* ExtendedState::FindEnemyScale(std::uint32_t enemy_id) const noexcept
{
    const auto it = std::lower_bound(m_enemy_scales.begin(), m_enemy_scales.end(), enemy_id,
                                     [](const EnemyScaleEntry& e, std::uint32_t key)
                                     { return e.enemy_id < key; });
    if (it != m_enemy_scales.end() && it->enemy_id == enemy_id)
    {
        return &it->spec;
    }
    return m_has_global_enemy_scale ? &m_global_enemy_scale : nullptr;
}

std::int64_t ExtendedState::ScaleEnemyDamage(std::uint32_t enemy_id, std::int64_t damage,
                                             bool outgoing, bool magical) const noexcept
{
    const EnemyScaleSpec* spec = FindEnemyScale(enemy_id);
    if (spec == nullptr)
    {
        return damage;
    }
    const double mult = outgoing ? (magical ? spec->mag_out_mult : spec->phys_out_mult)
                                 : (magical ? spec->mag_in_mult : spec->phys_in_mult);
    return std::max<std::int64_t>(0, ScaleMultFlat(damage, mult, 0));
}

std::int64_t ExtendedState::ScaleEnemyExp(std::uint32_t enemy_id, std::int64_t exp) const noexcept
{
    const EnemyScaleSpec* spec = FindEnemyScale(enemy_id);
    if (spec == nullptr)
    {
        return exp;
    }
    return std::max<std::int64_t>(0, ScaleMultFlat(exp, spec->exp_mult, spec->exp_flat));
}

std::int64_t ExtendedState::ScaleEnemyZenny(std::uint32_t enemy_id,
                                            std::int64_t zenny) const noexcept
{
    const EnemyScaleSpec* spec = FindEnemyScale(enemy_id);
    if (spec == nullptr)
    {
        return zenny;
    }
    return std::max<std::int64_t>(0, ScaleMultFlat(zenny, spec->zenny_mult, spec->zenny_flat));
}

void ExtendedState::ApplyEnemyScaleToStats(std::uint32_t enemy_id,
                                           ExtendedStats& stats) const noexcept
{
    const EnemyScaleSpec* spec = FindEnemyScale(enemy_id);
    if (spec == nullptr)
    {
        return;
    }
    stats.level = ApplyStatScale(stats.level, spec->level);
    stats.max_hp = ApplyStatScale(stats.max_hp, spec->hp);
    stats.hp = ApplyStatScale(stats.hp, spec->hp);
    stats.max_ap = ApplyStatScale(stats.max_ap, spec->ap);
    stats.ap = ApplyStatScale(stats.ap, spec->ap);
}

void ExtendedState::QueueEnemySpawn(const EnemySpawnRequest& request)
{
    m_pending_spawns.push_back(request);
}

bool ExtendedState::PopEnemySpawn(EnemySpawnRequest& out) noexcept
{
    if (m_pending_spawns.empty())
    {
        return false;
    }
    out = m_pending_spawns.front();
    m_pending_spawns.erase(m_pending_spawns.begin());
    return true;
}

void ExtendedState::Serialize(std::vector<std::uint8_t>& out) const
{
    out.clear();
    AppendU32(out, kFormatMagic);
    AppendU32(out, kFormatVersion);

    AppendU32(out, static_cast<std::uint32_t>(m_entities.size()));
    for (const ExtendedEntity& e : m_entities)
    {
        AppendString(out, e.id);
        AppendString(out, e.kind);
        out.push_back(e.active ? 1U : 0U);
        AppendI64(out, e.stats.hp);
        AppendI64(out, e.stats.max_hp);
        AppendI64(out, e.stats.ap);
        AppendI64(out, e.stats.max_ap);
        AppendI64(out, e.stats.exp);
        AppendI64(out, e.stats.zenny);
        AppendI64(out, e.stats.level);
        AppendU32(out, static_cast<std::uint32_t>(e.stats.attrs.size()));
        for (const ExtendedAttr& a : e.stats.attrs)
        {
            AppendString(out, a.key);
            AppendF64(out, a.value);
        }
    }

    AppendU32(out, static_cast<std::uint32_t>(m_ability_counts.size()));
    for (const ExtendedCountEntry& c : m_ability_counts)
    {
        AppendU32(out, c.id);
        AppendI64(out, c.count);
    }

    AppendU32(out, static_cast<std::uint32_t>(m_inventory_counts.size()));
    for (const ExtendedCountEntry& c : m_inventory_counts)
    {
        AppendU32(out, c.id);
        AppendI64(out, c.count);
    }

    out.push_back(m_has_global_enemy_scale ? 1U : 0U);
    if (m_has_global_enemy_scale)
    {
        SerializeScaleSpec(out, m_global_enemy_scale);
    }
    AppendU32(out, static_cast<std::uint32_t>(m_enemy_scales.size()));
    for (const EnemyScaleEntry& entry : m_enemy_scales)
    {
        AppendU32(out, entry.enemy_id);
        SerializeScaleSpec(out, entry.spec);
    }
}

bool ExtendedState::Deserialize(std::span<const std::uint8_t> bytes)
{
    Reader r(bytes);
    std::uint32_t magic = 0U;
    std::uint32_t version = 0U;
    if (!r.ReadU32(magic) || !r.ReadU32(version) || magic != kFormatMagic ||
        version != kFormatVersion)
    {
        return false;
    }

    ExtendedState next;
    std::uint32_t entity_count = 0U;
    if (!r.ReadU32(entity_count) || entity_count > kMaxCodecItems || entity_count > r.Remaining())
    {
        return false;
    }
    next.m_entities.reserve(entity_count);
    for (std::uint32_t i = 0U; i < entity_count; ++i)
    {
        std::string id;
        std::string kind;
        std::uint8_t active_byte = 0U;
        if (!r.ReadString(id) || !r.ReadString(kind) || !r.ReadU8(active_byte) || active_byte > 1U)
        {
            return false;
        }
        ExtendedEntity& e = next.UpsertEntity(id, kind);
        e.active = active_byte != 0U;
        if (!r.ReadI64(e.stats.hp) || !r.ReadI64(e.stats.max_hp) || !r.ReadI64(e.stats.ap) ||
            !r.ReadI64(e.stats.max_ap) || !r.ReadI64(e.stats.exp) || !r.ReadI64(e.stats.zenny) ||
            !r.ReadI64(e.stats.level))
        {
            return false;
        }
        std::uint32_t attr_count = 0U;
        if (!r.ReadU32(attr_count) || attr_count > kMaxCodecItems || attr_count > r.Remaining())
        {
            return false;
        }
        e.stats.attrs.reserve(attr_count);
        for (std::uint32_t j = 0U; j < attr_count; ++j)
        {
            std::string key;
            double value = 0.0;
            if (!r.ReadString(key) || !r.ReadF64(value))
            {
                return false;
            }
            e.stats.SetAttr(key, value);
        }
    }

    auto read_counts = [&](std::vector<ExtendedCountEntry>& target) -> bool
    {
        std::uint32_t count = 0U;
        if (!r.ReadU32(count) || count > kMaxCodecItems || count > (r.Remaining() / 12U))
        {
            return false;
        }
        target.reserve(count);
        for (std::uint32_t i = 0U; i < count; ++i)
        {
            std::uint32_t id = 0U;
            std::int64_t val = 0;
            if (!r.ReadU32(id) || !r.ReadI64(val))
            {
                return false;
            }
            SetSortedCount(target, id, val);
        }
        return true;
    };
    if (!read_counts(next.m_ability_counts) || !read_counts(next.m_inventory_counts))
    {
        return false;
    }

    std::uint8_t has_global = 0U;
    if (!r.ReadU8(has_global) || has_global > 1U)
    {
        return false;
    }
    if (has_global != 0U)
    {
        EnemyScaleSpec global{};
        if (!DeserializeScaleSpec(r, global))
        {
            return false;
        }
        next.SetGlobalEnemyScale(global);
    }

    std::uint32_t scale_count = 0U;
    if (!r.ReadU32(scale_count) || scale_count > kMaxCodecItems || scale_count > r.Remaining())
    {
        return false;
    }
    next.m_enemy_scales.reserve(scale_count);
    for (std::uint32_t i = 0U; i < scale_count; ++i)
    {
        std::uint32_t enemy_id = 0U;
        EnemyScaleSpec spec{};
        if (!r.ReadU32(enemy_id) || !DeserializeScaleSpec(r, spec))
        {
            return false;
        }
        next.SetEnemyScale(enemy_id, spec);
    }
    if (r.Remaining() != 0U)
    {
        return false;
    }

    *this = std::move(next);
    return true;
}

ExtendedState& ActiveExtendedState() noexcept
{
    static ExtendedState s_state;
    return s_state;
}

void ResetExtendedState() noexcept
{
    ActiveExtendedState().Clear();
}

} // namespace bof3
