#include "game/text/text_service.h"

#include "console/bus/address_space.h"
#include "console/cdrom/disc.h"
#include "console/cdrom/disc_catalog.h"
#include "game/emi.h"
#include "game/hooks.h"
#include "game/text/text_aliases.h"
#include "game/text/text_inventory.h"
#include "game/text/text_provider.h"
#include "game/text/text_runtime.h"
#include "game/text_presentation.h"

#include "runtime/game.h"
#include "runtime/text_output.h"

#include <hooks/mods.h>

static_assert(bof3::kHookFixItemRollback == HOOK_FIX_ITEM_ROLLBACK);

#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <memory>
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
};

class Service final
{
public:
    Service(psx::IDiscSource& disc, psx::DiscCatalog catalog, runtime::TextOutput& output)
        : m_disc(disc), m_catalog(catalog), m_output(output), m_runtime(output)
    {
    }

    void Load(const Resident& item)
    {
        m_runtime.Forget(item.base, item.size);
        if (item.file >= m_catalog.files.size())
        {
            return;
        }
        const auto path = m_catalog.files[item.file].path;
        bool has_any = m_output.Contains(TextArchivePrefix(path));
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
        const auto bytes = m_disc.ReadFile(path);
        std::vector<EmiTocEntry> toc;
        if (bytes && ParseEmiToc(*bytes, toc) && item.entry < toc.size() &&
            toc[item.entry].load_arg == item.base && toc[item.entry].size == item.size)
        {
            m_runtime.Load(path, *bytes, item.entry);
        }
    }

    TextRuntime& Runtime() { return m_runtime; }

private:
    psx::IDiscSource& m_disc;
    psx::DiscCatalog m_catalog;
    runtime::TextOutput& m_output;
    TextRuntime m_runtime;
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
        const int style = va_arg(args, int);
        const auto* cell = presentation->Find(va_arg(args, const std::uint8_t*), style);
        return cell != nullptr ? cell->advance : fallback;
    }
    const int x = va_arg(args, int);
    const int y = va_arg(args, int);
    const int left = va_arg(args, int);
    const int style = va_arg(args, int);
    const auto* cell = presentation->Find(va_arg(args, const std::uint8_t*), style);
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
    const auto* cell = presentation->Find(va_arg(args, const std::uint8_t*), style);
    const int layer = va_arg(args, int);
    if (cell == nullptr)
    {
        return 0;
    }
    return cell->text.empty() || presentation->Draw(*cell, {x, y, glyph, style, palette, layer});
}

std::unique_ptr<Service> s_service;
std::vector<Resident> s_entries;
}

bool HasText(const runtime::TextOutput& output)
{
    return output.Contains("slus-00422.") || output.Contains("game.");
}

void ConnectText(psx::IDiscSource* disc, psx::DiscCatalog catalog, runtime::TextOutput* output)
{
    HookSystem::SetTextPresentation(nullptr);
    s_service.reset();
    if (output == nullptr || disc == nullptr)
    {
        s_entries.clear();
        return;
    }
    if (!HasText(*output))
    {
        return;
    }
    s_service = std::make_unique<Service>(*disc, catalog, *output);
    for (const auto& entry : s_entries)
    {
        s_service->Load(entry);
    }
    HookSystem::SetTextPresentation(&s_service->Runtime());
}

void TextTransfer(std::uint32_t base, std::uint32_t size, std::size_t file, std::size_t entry)
{
    if (!psx::InRam(base) || size == 0)
    {
        return;
    }
    std::erase_if(
        s_entries, [base, size](const Resident& row)
        { return row.base < base ? base - row.base < row.size : row.base - base < size; });
    const auto& item = s_entries.emplace_back(base, size, file, entry);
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
    out = TextValue(presentation, id, fallback, args);
    return true;
}

bool TryDispatchTextEvent(TextPresentation* presentation, int id, std::va_list args, int& out)
{
    if (id != HOOK_TEXT_GET && id != HOOK_TEXT_DRAW)
    {
        return false;
    }
    out = TextEvent(presentation, id, args);
    return true;
}
}
