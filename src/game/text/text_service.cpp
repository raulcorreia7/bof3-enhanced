#include "game/text/text_service.h"

#include "game/emi.h"
#include "game/hooks.h"
#include "game/text/text_aliases.h"
#include "game/text/text_inventory.h"
#include "game/text/text_provider.h"
#include "game/text/text_runtime.h"
#include "game/text_presentation.h"

#include "engine/core/memory/string_map.h"
#include "psx/bus/address_space.h"
#include "psx/cdrom/disc.h"
#include "psx/cdrom/disc_catalog.h"
#include "sdk/runtime/game.h"
#include "sdk/runtime/text_output.h"

#include <hooks/mods.h>

static_assert(bof3::kHookFixItemRollback == HOOK_FIX_ITEM_ROLLBACK);

#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <list>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace bof3
{
namespace
{
struct Resident
{
    std::uint32_t base;
    std::uint32_t size;
    std::size_t file;
    std::size_t entry;
    TextNameSource names;
};

class TextOutputApiBridge final : public runtime::TextOutput
{
public:
    explicit TextOutputApiBridge(runtime::TextOutputApi api) noexcept : m_api(api) {}

    void Reset(runtime::TextOutputApi api) noexcept { m_api = api; }

    [[nodiscard]] bool HasOutline() const override { return m_api.HasOutline(); }

    [[nodiscard]] bool Contains(std::string_view prefix) const override
    {
        return m_api.Contains(prefix);
    }

    [[nodiscard]] std::string_view Lookup(std::string_view key) const override
    {
        return m_api.Lookup(key);
    }

    [[nodiscard]] runtime::TextCluster MeasureNext(std::string_view text) const override
    {
        return m_api.MeasureNext(text);
    }

    bool Draw(std::string_view text, int x, int y, int width, int height, int palette = 0) override
    {
        return m_api.Draw(text, x, y, width, height, palette);
    }

private:
    runtime::TextOutputApi m_api;
};

bool HasRegionText(const runtime::TextOutputApi* output, std::string_view serial) noexcept
{
    if (output == nullptr)
    {
        return false;
    }
    if (output->HasOutline() || output->Contains("game."))
    {
        return true;
    }
    const RegionTextLayout* layout = FindRegionTextLayout(serial);
    if (layout == nullptr)
    {
        return false;
    }
    std::string prefix(layout->key_prefix);
    prefix.push_back('.');
    return output->Contains(prefix);
}

class Service final
{
public:
    Service(psx::IDiscSource& disc, psx::DiscCatalog catalog, runtime::TextOutputApi output)
        : m_disc(disc), m_catalog(catalog), m_output(output),
          m_runtime(m_output, TextRuntime::kDefaultViewportWidth, catalog.serial)
    {
    }

    [[nodiscard]] bool MatchesDisc(const psx::IDiscSource* disc,
                                   const psx::DiscCatalog& catalog) const noexcept
    {
        return &m_disc == disc && m_catalog.serial == catalog.serial &&
               m_catalog.files.data() == catalog.files.data() &&
               m_catalog.files.size() == catalog.files.size();
    }

    [[nodiscard]] std::string_view Serial() const noexcept { return m_catalog.serial; }

    [[nodiscard]] std::uint64_t ContentRevision() const noexcept
    {
        return m_runtime.ContentRevision();
    }

    void SetContentRevision(std::uint64_t revision) noexcept
    {
        m_runtime.SetContentRevision(revision);
    }

    // Rebuilds all resident tables from in-memory cached EMI archives without re-reading disc.
    void RebuildResident(runtime::TextOutputApi output, std::span<const Resident> entries,
                         std::uint64_t content_revision)
    {
        m_output.Reset(output);
        m_runtime.Clear();
        m_runtime.SetContentRevision(content_revision);
        for (const auto& entry : entries)
        {
            Load(entry);
        }
    }

    void Load(const Resident& item)
    {
        m_runtime.Forget(item.base, item.size);
        if (item.file >= m_catalog.files.size() ||
            FindRegionTextLayout(m_catalog.serial) == nullptr)
        {
            return;
        }
        const auto path = m_catalog.files[item.file].path;
        bool has_any = m_output.Contains(TextArchivePrefix(path, m_catalog.serial));
        if (!has_any)
        {
            for (const auto& prefix : ArchiveSemanticPrefixes(path))
            {
                if (m_output.Contains(prefix))
                {
                    has_any = true;
                    break;
                }
            }
        }
        if (!has_any)
        {
            return;
        }
        const auto* cached = ReadCachedArchive(path);
        if (cached != nullptr && item.entry < cached->toc.size() &&
            cached->toc[item.entry].load_arg == item.base &&
            cached->toc[item.entry].size == item.size)
        {
            m_runtime.Load(path, cached->bytes, item.entry, item.names);
        }
    }

    TextRuntime& Runtime() { return m_runtime; }

private:
    struct CachedArchive
    {
        std::string path;
        std::vector<std::uint8_t> bytes;
        std::vector<EmiTocEntry> toc;
    };

    static constexpr std::size_t kMaxCachedArchives = 8U;
    static constexpr std::size_t kMaxCachedBytes = 8UZ * 1024UZ * 1024UZ;

    const CachedArchive* ReadCachedArchive(std::string_view path)
    {
        if (const auto it = m_cache_index.find(path); it != m_cache_index.end())
        {
            m_cache_lru.splice(m_cache_lru.begin(), m_cache_lru, it->second);
            return &(*it->second);
        }
        auto bytes = m_disc.ReadFile(path);
        if (!bytes)
        {
            return nullptr;
        }
        std::vector<EmiTocEntry> toc;
        if (!ParseEmiToc(*bytes, toc))
        {
            return nullptr;
        }
        const std::size_t entry_bytes = bytes->size();
        while (!m_cache_lru.empty() && (m_cache_lru.size() >= kMaxCachedArchives ||
                                        m_cached_bytes + entry_bytes > kMaxCachedBytes))
        {
            const auto& victim = m_cache_lru.back();
            m_cached_bytes -= victim.bytes.size();
            m_cache_index.erase(victim.path);
            m_cache_lru.pop_back();
        }
        m_cache_lru.push_front(CachedArchive{
            .path = std::string(path),
            .bytes = std::move(*bytes),
            .toc = std::move(toc),
        });
        m_cached_bytes += m_cache_lru.front().bytes.size();
        m_cache_index.emplace(m_cache_lru.front().path, m_cache_lru.begin());
        return &m_cache_lru.front();
    }

    psx::IDiscSource& m_disc;
    psx::DiscCatalog m_catalog;
    TextOutputApiBridge m_output;
    TextRuntime m_runtime;
    std::list<CachedArchive> m_cache_lru;
    core::memory::StringMap<std::list<CachedArchive>::iterator> m_cache_index;
    std::size_t m_cached_bytes = 0U;
};

std::int64_t TextValue(TextPresentation* presentation, int id, std::int64_t fallback,
                       std::va_list args)
{
    if (presentation == nullptr)
    {
        return fallback;
    }
    if (id == HOOK_TEXT_ADVANCE)
    {
        (void)va_arg(args, int);
        (void)va_arg(args, int);
        const auto* cell = presentation->CellAt(va_arg(args, const std::uint8_t*));
        return cell != nullptr ? cell->advance : fallback;
    }
    const int x = va_arg(args, int);
    const int y = va_arg(args, int);
    const int left = va_arg(args, int);
    const int style = va_arg(args, int);
    const auto* cell = presentation->CellAt(va_arg(args, const std::uint8_t*));
    return cell != nullptr ? static_cast<int>(cell->Wrap(x, left, presentation->Right(y, style)))
                           : fallback;
}

int TextEvent(TextPresentation* presentation, int id, std::va_list args)
{
    if (presentation == nullptr)
    {
        return 0;
    }
    if (id == HOOK_TEXT_GET)
    {
        const auto* source = va_arg(args, const std::uint8_t*);
        const TextRequest request{va_arg(args, int), va_arg(args, int), va_arg(args, int),
                                  va_arg(args, int)};
        presentation->Observe(source, request);
        return 0;
    }
    const int x = va_arg(args, int);
    const int y = va_arg(args, int);
    const int glyph = va_arg(args, int);
    const int style = va_arg(args, int);
    const int palette = va_arg(args, int);
    const auto* cell = presentation->CellAt(va_arg(args, const std::uint8_t*));
    const int layer = va_arg(args, int);
    const TextPosition position{x, y, glyph, style, palette, layer};
    if (cell == nullptr)
    {
        return presentation->DrawGlyph(position);
    }
    return cell->text.empty() || presentation->Draw(*cell, position);
}

std::unique_ptr<Service> s_service;
std::vector<Resident> s_entries;
} // namespace

bool HasText(const runtime::TextOutputApi* output) noexcept
{
    return HasRegionText(output, kDefaultTextRegionSerial);
}

void ConnectText(psx::IDiscSource* disc, psx::DiscCatalog catalog,
                 const runtime::TextOutputApi* output) noexcept
{
    if (output == nullptr || disc == nullptr)
    {
        HookSystem::SetTextPresentation(nullptr);
        s_service.reset();
        s_entries.clear();
        return;
    }
    if (FindRegionTextLayout(catalog.serial) == nullptr || !HasRegionText(output, catalog.serial))
    {
        HookSystem::SetTextPresentation(nullptr);
        if (s_service && !s_service->MatchesDisc(disc, catalog))
        {
            s_service.reset();
        }
        return;
    }
    if (s_service && s_service->MatchesDisc(disc, catalog))
    {
        s_service->RebuildResident(*output, s_entries, s_service->ContentRevision() + 1U);
        HookSystem::SetTextPresentation(&s_service->Runtime());
        return;
    }
    HookSystem::SetTextPresentation(nullptr);
    s_service = std::make_unique<Service>(*disc, catalog, *output);
    s_service->RebuildResident(*output, s_entries, 1U);
    HookSystem::SetTextPresentation(&s_service->Runtime());
}

void RefreshTextRevision(std::uint64_t content_revision,
                         const runtime::TextOutputApi* output) noexcept
{
    if (!s_service || s_service->ContentRevision() == content_revision)
    {
        return;
    }
    if (output == nullptr || !HasRegionText(output, s_service->Serial()))
    {
        HookSystem::SetTextPresentation(nullptr);
        s_service->SetContentRevision(content_revision);
        return;
    }
    s_service->RebuildResident(*output, s_entries, content_revision);
    HookSystem::SetTextPresentation(&s_service->Runtime());
}

std::uint64_t ActiveTextContentRevision() noexcept
{
    return s_service ? s_service->ContentRevision() : 0U;
}

void TextTransfer(std::uint32_t base, std::uint32_t size, std::size_t file, std::size_t entry,
                  TextNameSource names)
{
    if (!psx::InRam(base) || size == 0U)
    {
        return;
    }
    // A smaller overlay can leave valid names beyond its end. Replay partial writes in
    // transfer order so Forget invalidates exactly the same messages after a locale switch.
    std::erase_if(
        s_entries, [base, size](const Resident& row)
        { return row.base >= base && row.size <= size && row.base - base <= size - row.size; });
    const auto& item = s_entries.emplace_back(base, size, file, entry, names);
    if (s_service)
    {
        s_service->Load(item);
    }
}

bool TryDispatchTextValue(TextPresentation* presentation, int id, std::int64_t fallback,
                          std::va_list args, std::int64_t& out)
{
    if (id != HOOK_TEXT_ADVANCE && id != HOOK_TEXT_WRAP)
    {
        return false;
    }
    std::va_list copy;
    va_copy(copy, args);
    out = TextValue(presentation, id, fallback, copy);
    va_end(copy);
    return true;
}

bool TryDispatchTextEvent(TextPresentation* presentation, int id, std::va_list args, int& out)
{
    if (id != HOOK_TEXT_GET && id != HOOK_TEXT_DRAW)
    {
        return false;
    }
    std::va_list copy;
    va_copy(copy, args);
    out = TextEvent(presentation, id, copy);
    va_end(copy);
    return true;
}
} // namespace bof3
