#include "game/text/text_service.h"

#include "console/bus/address_space.h"
#include "console/cdrom/disc.h"
#include "console/gpu/video.h"
#include "game/emi.h"
#include "game/hooks.h"
#include "game/text/text_inventory.h"
#include "game/text/text_provider.h"
#include "game/text/text_runtime.h"
#include "game/text/text_table.h"

#include "runtime/game.h"
#include "runtime/text_output.h"

#include <cstddef>
#include <cstdint>
#include <format>
#include <hooks/mods.h>
#include <memory>
#include <string_view>
#include <vector>

namespace game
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

class Service final : public TextRuntime::Output
{
public:
    Service(psx::IDiscSource& disc, psx::DiscCatalog catalog, machine::TextOutput& output)
        : m_disc(disc), m_catalog(catalog), m_output(output), m_runtime(*this)
    {
    }

    [[nodiscard]] std::string_view Lookup(TextKey key) const override
    {
        return m_output.Lookup(std::format("{}.{}", key.table, key.slot));
    }

    [[nodiscard]] TextCluster MeasureNext(std::string_view text) const override
    {
        const auto cluster = m_output.MeasureNext(text);
        return {cluster.bytes, cluster.advance, cluster.break_before};
    }

    [[nodiscard]] int Right(int /*y*/, int /*style*/) const override
    {
        return psx::kRetailViewportWidth;
    }

    bool Submit(const TextCell& cell, TextPosition position) override
    {
        constexpr int kSmallGlyphHeight = 8;
        constexpr int kNormalGlyphHeight = 12;
        const bool small = position.style == HOOK_TEXT_SMALL ||
                           position.style == HOOK_TEXT_SMALL_ALT ||
                           position.style == HOOK_TEXT_GLYPH;
        return m_output.Draw(cell.text, position.x, position.y, cell.advance,
                             small ? kSmallGlyphHeight : kNormalGlyphHeight);
    }

    void Load(const Resident& item)
    {
        m_runtime.Forget(item.base, item.size);
        if (item.file >= m_catalog.files.size())
        {
            return;
        }
        const auto path = m_catalog.files[item.file].path;
        if (!m_output.Contains(TextArchivePrefix(path)))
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
    machine::TextOutput& m_output;
    TextRuntime m_runtime;
};

std::unique_ptr<Service> s_service;
std::vector<Resident> s_entries;
}

bool HasText(const machine::TextOutput& output)
{
    return output.Contains("slus-00422.");
}

void ConnectText(psx::IDiscSource* disc, psx::DiscCatalog catalog, machine::TextOutput* output)
{
    SetTextPresentation(nullptr);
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
    SetTextPresentation(&s_service->Runtime());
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
}
