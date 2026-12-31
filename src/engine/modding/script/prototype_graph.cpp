#include "engine/modding/script/prototype_graph.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <limits>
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
constexpr std::array<std::uint8_t, 4> kLiveDiffMagic = {'B', 'P', 'G', 'D'};
constexpr std::uint32_t kLiveDiffVersion = 1U;
constexpr std::size_t kMaxDiffDepth = 32U;

enum class ValueTag : std::uint8_t
{
    Nil = 0U,
    Bool = 1U,
    Int64 = 2U,
    Double = 3U,
    String = 4U,
    Array = 5U,
    Table = 6U,
};

// Minimal self-contained SHA-256 (FIPS 180-4) so PrototypeGraph stays 100% STL-only.
class Sha256
{
public:
    void Update(std::span<const std::uint8_t> bytes) noexcept
    {
        for (const std::uint8_t b : bytes)
        {
            m_block[m_block_len++] = b;
            m_total_bits += 8ULL;
            if (m_block_len == 64U)
            {
                Compress(m_block.data());
                m_block_len = 0U;
            }
        }
    }

    void UpdateU8(std::uint8_t v) noexcept { Update(std::span<const std::uint8_t>(&v, 1U)); }

    void UpdateU32(std::uint32_t v) noexcept
    {
        const std::array<std::uint8_t, 4> buf = {
            static_cast<std::uint8_t>(v & 0xFFU),
            static_cast<std::uint8_t>((v >> 8U) & 0xFFU),
            static_cast<std::uint8_t>((v >> 16U) & 0xFFU),
            static_cast<std::uint8_t>((v >> 24U) & 0xFFU),
        };
        Update(buf);
    }

    void UpdateU64(std::uint64_t v) noexcept
    {
        std::array<std::uint8_t, 8> buf{};
        for (std::size_t i = 0U; i < buf.size(); ++i)
        {
            buf[i] = static_cast<std::uint8_t>((v >> (i * 8U)) & 0xFFU);
        }
        Update(buf);
    }

    void UpdateString(std::string_view s) noexcept
    {
        UpdateU64(static_cast<std::uint64_t>(s.size()));
        if (!s.empty())
        {
            Update(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(s.data()),
                                                 s.size()));
        }
    }

    [[nodiscard]] std::string FinalizeHex()
    {
        const std::uint64_t bits = m_total_bits;
        UpdateU8(0x80U);
        while (m_block_len != 56U)
        {
            UpdateU8(0x00U);
        }
        for (int shift = 56; shift >= 0; shift -= 8)
        {
            UpdateU8(static_cast<std::uint8_t>((bits >> static_cast<unsigned>(shift)) & 0xFFU));
        }
        static constexpr char kHex[] = "0123456789abcdef";
        std::string out;
        out.reserve(64U);
        for (const std::uint32_t word : m_state)
        {
            for (int shift = 28; shift >= 0; shift -= 4)
            {
                out.push_back(kHex[(word >> static_cast<unsigned>(shift)) & 0xFU]);
            }
        }
        return out;
    }

private:
    void Compress(const std::uint8_t* chunk) noexcept
    {
        static constexpr std::array<std::uint32_t, 64> kK = {
            0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U, 0x3956c25bU, 0x59f111f1U,
            0x923f82a4U, 0xab1c5ed5U, 0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U,
            0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U, 0xe49b69c1U, 0xefbe4786U,
            0x0fc19dc6U, 0x240ca1ccU, 0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
            0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U, 0xc6e00bf3U, 0xd5a79147U,
            0x06ca6351U, 0x14292967U, 0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U,
            0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U, 0xa2bfe8a1U, 0xa81a664bU,
            0xc24b8b70U, 0xc76c51a3U, 0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
            0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U, 0x391c0cb3U, 0x4ed8aa4aU,
            0x5b9cca4fU, 0x682e6ff3U, 0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U,
            0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U,
        };
        std::array<std::uint32_t, 64> w{};
        for (std::size_t i = 0U; i < 16U; ++i)
        {
            const std::size_t o = i * 4U;
            w[i] = (static_cast<std::uint32_t>(chunk[o]) << 24U) |
                   (static_cast<std::uint32_t>(chunk[o + 1U]) << 16U) |
                   (static_cast<std::uint32_t>(chunk[o + 2U]) << 8U) |
                   static_cast<std::uint32_t>(chunk[o + 3U]);
        }
        for (std::size_t i = 16U; i < 64U; ++i)
        {
            const std::uint32_t s0 =
                std::rotr(w[i - 15U], 7) ^ std::rotr(w[i - 15U], 18) ^ (w[i - 15U] >> 3U);
            const std::uint32_t s1 =
                std::rotr(w[i - 2U], 17) ^ std::rotr(w[i - 2U], 19) ^ (w[i - 2U] >> 10U);
            w[i] = w[i - 16U] + s0 + w[i - 7U] + s1;
        }
        std::uint32_t a = m_state[0];
        std::uint32_t b = m_state[1];
        std::uint32_t c = m_state[2];
        std::uint32_t d = m_state[3];
        std::uint32_t e = m_state[4];
        std::uint32_t f = m_state[5];
        std::uint32_t g = m_state[6];
        std::uint32_t h = m_state[7];
        for (std::size_t i = 0U; i < 64U; ++i)
        {
            const std::uint32_t s1 = std::rotr(e, 6) ^ std::rotr(e, 11) ^ std::rotr(e, 25);
            const std::uint32_t ch = (e & f) ^ ((~e) & g);
            const std::uint32_t temp1 = h + s1 + ch + kK[i] + w[i];
            const std::uint32_t s0 = std::rotr(a, 2) ^ std::rotr(a, 13) ^ std::rotr(a, 22);
            const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const std::uint32_t temp2 = s0 + maj;
            h = g;
            g = f;
            f = e;
            e = d + temp1;
            d = c;
            c = b;
            b = a;
            a = temp1 + temp2;
        }
        m_state[0] += a;
        m_state[1] += b;
        m_state[2] += c;
        m_state[3] += d;
        m_state[4] += e;
        m_state[5] += f;
        m_state[6] += g;
        m_state[7] += h;
    }

    std::array<std::uint32_t, 8> m_state = {
        0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
        0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U,
    };
    std::array<std::uint8_t, 64> m_block{};
    std::size_t m_block_len = 0U;
    std::uint64_t m_total_bits = 0ULL;
};

std::uint64_t CanonicalDoubleBits(double value) noexcept
{
    if (std::isnan(value))
    {
        return 0x7ff8000000000000ULL;
    }
    if (value == 0.0)
    {
        value = 0.0;
    }
    return std::bit_cast<std::uint64_t>(value);
}

void HashTable(Sha256& hasher, const PrototypeTable& table);

void HashValue(Sha256& hasher, const PrototypeValue& value)
{
    if (value.IsNil())
    {
        hasher.UpdateU8(static_cast<std::uint8_t>(ValueTag::Nil));
    }
    else if (const auto* b = std::get_if<bool>(&value.data); b != nullptr)
    {
        hasher.UpdateU8(static_cast<std::uint8_t>(ValueTag::Bool));
        hasher.UpdateU8(*b ? 1U : 0U);
    }
    else if (const auto* i = std::get_if<std::int64_t>(&value.data); i != nullptr)
    {
        hasher.UpdateU8(static_cast<std::uint8_t>(ValueTag::Int64));
        hasher.UpdateU64(static_cast<std::uint64_t>(*i));
    }
    else if (const auto* d = std::get_if<double>(&value.data); d != nullptr)
    {
        hasher.UpdateU8(static_cast<std::uint8_t>(ValueTag::Double));
        hasher.UpdateU64(CanonicalDoubleBits(*d));
    }
    else if (const auto* s = std::get_if<std::string>(&value.data); s != nullptr)
    {
        hasher.UpdateU8(static_cast<std::uint8_t>(ValueTag::String));
        hasher.UpdateString(*s);
    }
    else if (const PrototypeArray* arr = value.AsArray(); arr != nullptr)
    {
        hasher.UpdateU8(static_cast<std::uint8_t>(ValueTag::Array));
        hasher.UpdateU64(static_cast<std::uint64_t>(arr->size()));
        for (const PrototypeValue& elem : *arr)
        {
            HashValue(hasher, elem);
        }
    }
    else if (const PrototypeTable* tbl = value.AsTable(); tbl != nullptr)
    {
        hasher.UpdateU8(static_cast<std::uint8_t>(ValueTag::Table));
        HashTable(hasher, *tbl);
    }
}

void HashTable(Sha256& hasher, const PrototypeTable& table)
{
    hasher.UpdateU64(static_cast<std::uint64_t>(table.size()));
    for (const auto& [key, val] : table)
    {
        hasher.UpdateString(key);
        HashValue(hasher, val);
    }
}

void AppendU32Le(std::vector<std::uint8_t>& out, std::uint32_t v)
{
    out.push_back(static_cast<std::uint8_t>(v & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((v >> 8U) & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((v >> 16U) & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((v >> 24U) & 0xFFU));
}

void AppendU64Le(std::vector<std::uint8_t>& out, std::uint64_t v)
{
    for (std::size_t i = 0U; i < 8U; ++i)
    {
        out.push_back(static_cast<std::uint8_t>((v >> (i * 8U)) & 0xFFU));
    }
}

void AppendStr(std::vector<std::uint8_t>& out, std::string_view s)
{
    AppendU32Le(out, static_cast<std::uint32_t>(s.size()));
    out.insert(out.end(), reinterpret_cast<const std::uint8_t*>(s.data()),
               reinterpret_cast<const std::uint8_t*>(s.data()) + s.size());
}

void EncodeTable(std::vector<std::uint8_t>& out, const PrototypeTable& table);

void EncodeValue(std::vector<std::uint8_t>& out, const PrototypeValue& value)
{
    if (value.IsNil())
    {
        out.push_back(static_cast<std::uint8_t>(ValueTag::Nil));
    }
    else if (const auto* b = std::get_if<bool>(&value.data); b != nullptr)
    {
        out.push_back(static_cast<std::uint8_t>(ValueTag::Bool));
        out.push_back(*b ? 1U : 0U);
    }
    else if (const auto* i = std::get_if<std::int64_t>(&value.data); i != nullptr)
    {
        out.push_back(static_cast<std::uint8_t>(ValueTag::Int64));
        AppendU64Le(out, static_cast<std::uint64_t>(*i));
    }
    else if (const auto* d = std::get_if<double>(&value.data); d != nullptr)
    {
        out.push_back(static_cast<std::uint8_t>(ValueTag::Double));
        AppendU64Le(out, CanonicalDoubleBits(*d));
    }
    else if (const auto* s = std::get_if<std::string>(&value.data); s != nullptr)
    {
        out.push_back(static_cast<std::uint8_t>(ValueTag::String));
        AppendStr(out, *s);
    }
    else if (const PrototypeArray* arr = value.AsArray(); arr != nullptr)
    {
        out.push_back(static_cast<std::uint8_t>(ValueTag::Array));
        AppendU32Le(out, static_cast<std::uint32_t>(arr->size()));
        for (const PrototypeValue& elem : *arr)
        {
            EncodeValue(out, elem);
        }
    }
    else if (const PrototypeTable* tbl = value.AsTable(); tbl != nullptr)
    {
        out.push_back(static_cast<std::uint8_t>(ValueTag::Table));
        EncodeTable(out, *tbl);
    }
}

void EncodeTable(std::vector<std::uint8_t>& out, const PrototypeTable& table)
{
    AppendU32Le(out, static_cast<std::uint32_t>(table.size()));
    for (const auto& [key, val] : table)
    {
        AppendStr(out, key);
        EncodeValue(out, val);
    }
}

struct DiffReader
{
    std::span<const std::uint8_t> data;
    std::size_t pos = 0U;

    bool ReadU8(std::uint8_t& out) noexcept
    {
        if (pos >= data.size())
        {
            return false;
        }
        out = data[pos++];
        return true;
    }

    bool ReadU32(std::uint32_t& out) noexcept
    {
        if (data.size() - pos < 4U)
        {
            return false;
        }
        out = static_cast<std::uint32_t>(data[pos]) |
              (static_cast<std::uint32_t>(data[pos + 1U]) << 8U) |
              (static_cast<std::uint32_t>(data[pos + 2U]) << 16U) |
              (static_cast<std::uint32_t>(data[pos + 3U]) << 24U);
        pos += 4U;
        return true;
    }

    bool ReadU64(std::uint64_t& out) noexcept
    {
        if (data.size() - pos < 8U)
        {
            return false;
        }
        out = 0ULL;
        for (std::size_t i = 0U; i < 8U; ++i)
        {
            out |= static_cast<std::uint64_t>(data[pos + i]) << (i * 8U);
        }
        pos += 8U;
        return true;
    }

    bool ReadStr(std::string& out)
    {
        std::uint32_t len = 0U;
        if (!ReadU32(len) || len > data.size() - pos)
        {
            return false;
        }
        out.assign(reinterpret_cast<const char*>(data.data() + pos), len);
        pos += len;
        return true;
    }
};

bool DecodeTable(DiffReader& rd, PrototypeTable& out, std::size_t depth);

bool DecodeValue(DiffReader& rd, PrototypeValue& out, std::size_t depth)
{
    if (depth > kMaxDiffDepth)
    {
        return false;
    }
    std::uint8_t raw_tag = 0U;
    if (!rd.ReadU8(raw_tag))
    {
        return false;
    }
    switch (static_cast<ValueTag>(raw_tag))
    {
    case ValueTag::Nil:
        out = PrototypeValue{};
        return true;
    case ValueTag::Bool:
    {
        std::uint8_t b = 0U;
        if (!rd.ReadU8(b) || b > 1U)
        {
            return false;
        }
        out = PrototypeValue(b != 0U);
        return true;
    }
    case ValueTag::Int64:
    {
        std::uint64_t v = 0ULL;
        if (!rd.ReadU64(v))
        {
            return false;
        }
        out = PrototypeValue(static_cast<std::int64_t>(v));
        return true;
    }
    case ValueTag::Double:
    {
        std::uint64_t bits = 0ULL;
        if (!rd.ReadU64(bits))
        {
            return false;
        }
        out = PrototypeValue(std::bit_cast<double>(bits));
        return true;
    }
    case ValueTag::String:
    {
        std::string s;
        if (!rd.ReadStr(s))
        {
            return false;
        }
        out = PrototypeValue(std::move(s));
        return true;
    }
    case ValueTag::Array:
    {
        std::uint32_t count = 0U;
        if (!rd.ReadU32(count))
        {
            return false;
        }
        PrototypeArray arr;
        arr.reserve(std::min<std::size_t>(count, 4096U));
        for (std::uint32_t i = 0U; i < count; ++i)
        {
            PrototypeValue elem;
            if (!DecodeValue(rd, elem, depth + 1U))
            {
                return false;
            }
            arr.push_back(std::move(elem));
        }
        out = PrototypeValue(std::move(arr));
        return true;
    }
    case ValueTag::Table:
    {
        PrototypeTable tbl;
        if (!DecodeTable(rd, tbl, depth + 1U))
        {
            return false;
        }
        out = PrototypeValue(std::move(tbl));
        return true;
    }
    }
    return false;
}

bool DecodeTable(DiffReader& rd, PrototypeTable& out, std::size_t depth)
{
    if (depth > kMaxDiffDepth)
    {
        return false;
    }
    std::uint32_t count = 0U;
    if (!rd.ReadU32(count))
    {
        return false;
    }
    out.clear();
    for (std::uint32_t i = 0U; i < count; ++i)
    {
        std::string key;
        PrototypeValue val;
        if (!rd.ReadStr(key) || !DecodeValue(rd, val, depth + 1U))
        {
            return false;
        }
        out.insert_or_assign(std::move(key), std::move(val));
    }
    return true;
}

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
        bool existed = false;
    };

    // Stage only touched (category, id) entries in O(K) so multi-entry batches remain atomic on
    // validation failure without cloning the entire store.
    StoreMap delta;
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
        const PrototypeTable* base_entry = nullptr;
        if (const auto delta_dom = delta.find(spec.category); delta_dom != delta.end())
        {
            if (const auto delta_it = delta_dom->second.find(spec.id);
                delta_it != delta_dom->second.end())
            {
                base_entry = &delta_it->second;
            }
        }
        if (base_entry == nullptr)
        {
            base_entry = Get(spec.category, spec.id);
        }
        const bool existed = base_entry != nullptr;
        PrototypeTable next = existed ? *base_entry : PrototypeTable{};
        DeepMerge(next, spec.fields);
        if (auto ok = Validate(spec.category, spec.id, next); !ok)
        {
            return std::unexpected(std::move(ok.error()));
        }
        delta[spec.category][spec.id] = std::move(next);
        prepared.push_back(Prepared{
            .category = spec.category,
            .id = spec.id,
            .existed = existed,
        });
    }

    for (auto& [category, domain] : delta)
    {
        auto& dst_domain = m_entries[category];
        for (auto& [id, fields] : domain)
        {
            dst_domain[id] = std::move(fields);
        }
    }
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
    m_dropped_notifications = 0U;
}

void PrototypeGraph::SetValidator(PrototypeValidator validator)
{
    m_validator = std::move(validator);
}

void PrototypeGraph::SetOverflowCallback(PrototypeOverflowCallback callback)
{
    m_overflow_callback = std::move(callback);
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
    if (m_listeners.empty())
    {
        return;
    }
    if (m_notify_depth >= kMaxNotifyDepth)
    {
        ++m_dropped_notifications;
        if (m_overflow_callback)
        {
            m_overflow_callback(m_dropped_notifications);
        }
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

std::string PrototypeGraph::ComputeCanonicalSha256() const
{
    Sha256 hasher;
    hasher.UpdateString("BOF3_PROTO_GRAPH_V1");
    hasher.UpdateU64(static_cast<std::uint64_t>(m_entries.size()));
    for (const auto& [category, domain] : m_entries)
    {
        hasher.UpdateString(category);
        hasher.UpdateU64(static_cast<std::uint64_t>(domain.size()));
        for (const auto& [id, fields] : domain)
        {
            hasher.UpdateString(id);
            HashTable(hasher, fields);
        }
    }
    hasher.UpdateU64(static_cast<std::uint64_t>(m_tombstones.size()));
    for (const auto& [category, ids] : m_tombstones)
    {
        hasher.UpdateString(category);
        hasher.UpdateU64(static_cast<std::uint64_t>(ids.size()));
        for (const std::string& id : ids)
        {
            hasher.UpdateString(id);
        }
    }
    return hasher.FinalizeHex();
}

std::vector<std::uint8_t> PrototypeGraph::SerializeLiveDiff() const
{
    struct UpsertRef
    {
        std::string_view category;
        std::string_view id;
        const PrototypeTable* fields = nullptr;
    };

    std::vector<UpsertRef> upserts;
    for (const auto& [category, domain] : m_entries)
    {
        const auto base_dom = m_base.find(category);
        for (const auto& [id, fields] : domain)
        {
            bool matches_base = false;
            if (base_dom != m_base.end())
            {
                if (const auto base_it = base_dom->second.find(id);
                    base_it != base_dom->second.end() && base_it->second == fields)
                {
                    matches_base = true;
                }
            }
            if (!matches_base)
            {
                upserts.push_back(UpsertRef{category, id, &fields});
            }
        }
    }

    TombstoneMap removals = m_tombstones;
    for (const auto& [category, base_domain] : m_base)
    {
        const auto live_dom = m_entries.find(category);
        for (const auto& [id, _] : base_domain)
        {
            const bool present = live_dom != m_entries.end() && live_dom->second.contains(id);
            if (!present)
            {
                removals[category].insert(id);
            }
        }
    }

    std::size_t removal_count = 0U;
    for (const auto& [_, ids] : removals)
    {
        removal_count += ids.size();
    }

    std::vector<std::uint8_t> out(kLiveDiffMagic.begin(), kLiveDiffMagic.end());
    AppendU32Le(out, kLiveDiffVersion);
    AppendU32Le(out, static_cast<std::uint32_t>(upserts.size()));
    for (const UpsertRef& item : upserts)
    {
        AppendStr(out, item.category);
        AppendStr(out, item.id);
        EncodeTable(out, *item.fields);
    }
    AppendU32Le(out, static_cast<std::uint32_t>(removal_count));
    for (const auto& [category, ids] : removals)
    {
        for (const std::string& id : ids)
        {
            AppendStr(out, category);
            AppendStr(out, id);
        }
    }
    return out;
}

std::expected<void, std::string> PrototypeGraph::ApplyLiveDiff(std::span<const std::uint8_t> blob)
{
    if (blob.empty())
    {
        return {};
    }
    if (blob.size() < kLiveDiffMagic.size() + sizeof(std::uint32_t) ||
        std::memcmp(blob.data(), kLiveDiffMagic.data(), kLiveDiffMagic.size()) != 0)
    {
        return std::unexpected("invalid prototype live diff header");
    }
    DiffReader rd{blob, kLiveDiffMagic.size()};
    std::uint32_t version = 0U;
    if (!rd.ReadU32(version) || version != kLiveDiffVersion)
    {
        return std::unexpected("unsupported prototype live diff version");
    }
    std::uint32_t upsert_count = 0U;
    if (!rd.ReadU32(upsert_count))
    {
        return std::unexpected("truncated prototype live diff upsert count");
    }

    std::vector<PrototypeEntrySpec> upserts;
    upserts.reserve(std::min<std::size_t>(upsert_count, 4096U));
    for (std::uint32_t i = 0U; i < upsert_count; ++i)
    {
        PrototypeEntrySpec spec;
        if (!rd.ReadStr(spec.category) || !rd.ReadStr(spec.id) || !DecodeTable(rd, spec.fields, 0U))
        {
            return std::unexpected("truncated prototype live diff upsert entry");
        }
        if (auto ok = Validate(spec.category, spec.id, spec.fields); !ok)
        {
            return std::unexpected(std::move(ok.error()));
        }
        upserts.push_back(std::move(spec));
    }

    std::uint32_t removal_count = 0U;
    if (!rd.ReadU32(removal_count))
    {
        return std::unexpected("truncated prototype live diff removal count");
    }
    std::vector<std::pair<std::string, std::string>> removals;
    removals.reserve(std::min<std::size_t>(removal_count, 4096U));
    for (std::uint32_t i = 0U; i < removal_count; ++i)
    {
        std::string category;
        std::string id;
        if (!rd.ReadStr(category) || !rd.ReadStr(id) || category.empty() || id.empty())
        {
            return std::unexpected("invalid prototype live diff removal entry");
        }
        removals.emplace_back(std::move(category), std::move(id));
    }
    if (rd.pos != blob.size())
    {
        return std::unexpected("trailing bytes in prototype live diff");
    }

    StoreMap next_entries = m_base;
    TombstoneMap next_tombstones;
    for (auto& spec : upserts)
    {
        next_entries[spec.category][spec.id] = std::move(spec.fields);
    }
    for (const auto& [category, id] : removals)
    {
        if (const auto dom_it = next_entries.find(category); dom_it != next_entries.end())
        {
            dom_it->second.erase(id);
            if (dom_it->second.empty())
            {
                next_entries.erase(dom_it);
            }
        }
        next_tombstones[category].insert(id);
    }

    m_entries = std::move(next_entries);
    m_tombstones = std::move(next_tombstones);
    ++m_generation;
    for (const auto& [category, domain] : m_entries)
    {
        for (const auto& [id, fields] : domain)
        {
            Notify(PrototypeChangeKind::Updated, category, id, &fields);
        }
    }
    for (const auto& [category, ids] : m_tombstones)
    {
        for (const std::string& id : ids)
        {
            Notify(PrototypeChangeKind::Removed, category, id, nullptr);
        }
    }
    return {};
}

} // namespace modding
