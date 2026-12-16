#include "game/emi.h"

#include "console/bus/address_space.h"
#include "console/cdrom/disc.h"

#include "base/log.h"
#include "runtime/images.h"
#include "runtime/overlay_registry.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace
{
game::EmiLoader* s_active_loader = nullptr;

game::EmiLoader& DefaultLoader()
{
    static game::EmiLoader s_default;
    return s_default;
}

bool TransferCoversCode(const machine::ProgramImage& image, std::uint32_t destination,
                        std::uint32_t size)
{
    if (!image.HasCodeRange())
    {
        return true;
    }
    const std::uint64_t end = static_cast<std::uint64_t>(destination) + size;
    return destination <= image.code_begin && static_cast<std::uint64_t>(image.code_end) <= end;
}

}

namespace game
{

EmiLoader* EmiLoader::Active() noexcept
{
    return s_active_loader;
}

EmiLoader* EmiLoader::SetActive(EmiLoader* loader) noexcept
{
    EmiLoader* prev = s_active_loader;
    s_active_loader = loader;
    return prev;
}

void EmiLoader::ForgetClamped(std::uint32_t destination, std::uint32_t size) const
{
    constexpr std::uint64_t kRamEnd = static_cast<std::uint64_t>(psx::kRamBase) + psx::kRamSize;
    if (destination < psx::kRamBase || destination >= kRamEnd || size == 0 || m_registry == nullptr)
    {
        return;
    }
    const std::uint64_t end =
        std::min<std::uint64_t>(static_cast<std::uint64_t>(destination) + size, kRamEnd);
    m_registry->ForgetOverlapping(destination, static_cast<std::uint32_t>(end));
}

int EmiLoader::OnLoadEntry(std::uint32_t load_arg, std::uint32_t first_word,
                           std::uint32_t bytes_left)
{
    if (m_registry == nullptr || m_bindings.step == nullptr)
    {
        return 0;
    }
    bool evicted = false;
    if (*m_bindings.step == 0U)
    {
        m_entry_image = nullptr;
        m_registry->SetPendingTransferImage(std::nullopt);
        const std::size_t installed_before = m_registry->Installed().size();
        if (m_bindings.on_transfer != nullptr)
        {
            m_bindings.on_transfer(load_arg, bytes_left);
        }
        ForgetClamped(load_arg, bytes_left);
        evicted = m_registry->Installed().size() != installed_before;
        SelectEntryCandidate(load_arg, first_word, bytes_left);
    }

    if (m_entry_image == nullptr)
    {
        if (evicted)
        {
            m_registry->NotifyChanged();
        }
        return 0;
    }

    if (bytes_left <= psx::kSectorSize)
    {
        m_registry->Activate(*m_entry_image);
        m_entry_image = nullptr;
        m_registry->SetPendingTransferImage(std::nullopt);
        m_registry->NotifyChanged();
    }
    return 0;
}

std::uint32_t EmiLoader::ArchiveLba(std::uint32_t slot, std::uint32_t fallback) const
{
    return slot < m_archive_lbas.size() ? m_archive_lbas[slot] : fallback;
}

void EmiLoader::OnNextEntry(std::int32_t emi_slot, std::int32_t toc_slot) noexcept
{
    m_pending_emi_slot = emi_slot;
    // The loader reserves slot zero for the archive header. Overlay IDs start at payload zero.
    m_pending_emi_entry = toc_slot > 0 ? toc_slot - 1 : -1;
}

const machine::ProgramImage* EmiLoader::FindEmiImage(int slot, int entry) const
{
    if (!m_bindings.find_emi_image)
    {
        return m_registry->FindByEmi(slot, entry);
    }
    const int index = m_bindings.find_emi_image(slot, entry);
    const auto images = m_registry->All();
    if (index < 0 || static_cast<std::size_t>(index) >= images.size())
    {
        return nullptr;
    }
    const auto& image = images[static_cast<std::size_t>(index)];
    return image.IsActivatable() ? &image : nullptr;
}

void EmiLoader::SelectEntryCandidate(std::uint32_t load_arg, std::uint32_t first_word,
                                     std::uint32_t bytes_left)
{
    const std::int32_t emi_slot = m_pending_emi_slot;
    const std::int32_t emi_entry = m_pending_emi_entry;
    m_pending_emi_slot = -1;
    m_pending_emi_entry = -1;
    const auto* candidate = emi_slot >= 0 && emi_entry >= 0
                                ? FindEmiImage(emi_slot, emi_entry)
                                : m_registry->Find(load_arg, first_word);
    if (candidate == nullptr)
    {
        return;
    }
    if (TransferCoversCode(*candidate, load_arg, bytes_left))
    {
        m_entry_image = candidate;
        m_registry->SetPendingTransferImage(m_registry->ImageIndex(*candidate));
        return;
    }
    core::Log::Warn("game",
                    "skipping overlay \"{}\" at 0x{:08X}: transfer size 0x{:X} does "
                    "not cover code [0x{:08X}, 0x{:08X})",
                    candidate->name, load_arg, bytes_left, candidate->code_begin,
                    candidate->code_end);
}

bool EmiLoader::Install(machine::OverlayRegistry& registry, psx::IDiscSource& disc,
                        const EmiLoaderBindings& bindings)
{
    disc.BindSlotLbas({bindings.slot_lbas, bindings.slot_count});

    m_registry = &registry;
    m_bindings = bindings;
    const machine::ProgramImage* exe = registry.Named(bindings.exe_image_name);
    if (exe == nullptr)
    {
        core::Log::Error("game",
                         "the image table has no \"{}\"; this is not the supported disc version",
                         bindings.exe_image_name);
        return false;
    }

    m_archive_lbas.resize(bindings.slot_count);
    for (std::size_t slot = 0; slot < bindings.slot_count; ++slot)
    {
        m_archive_lbas[slot] = disc.ResolveFileLba(
            bindings.catalog, static_cast<std::uint32_t>(slot), bindings.slot_lbas[slot]);
    }

    m_entry_image = nullptr;
    m_pending_emi_slot = -1;
    m_pending_emi_entry = -1;
    registry.SetPendingTransferImage(std::nullopt);
    SetActive(this);
    registry.Activate(*exe);
    registry.SetAfterRestore(&ResetEmiPending);
    registry.NotifyChanged();
    return true;
}

void EmiLoader::ResetPending()
{
    m_entry_image = nullptr;
    m_pending_emi_slot = -1;
    m_pending_emi_entry = -1;
    if (m_registry != nullptr)
    {
        m_registry->SetPendingTransferImage(std::nullopt);
    }
}

bool InstallEmiLoader(machine::OverlayRegistry& registry, psx::IDiscSource& disc,
                      const EmiLoaderBindings& bindings)
{
    return DefaultLoader().Install(registry, disc, bindings);
}

void ResetEmiPending()
{
    if (EmiLoader* loader = EmiLoader::Active())
    {
        loader->ResetPending();
    }
}

}
