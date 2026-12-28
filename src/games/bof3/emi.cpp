#include "games/bof3/emi.h"

#include "compat/psx/bus/address_space.h"
#include "compat/psx/cdrom/disc.h"
#include "engine/core/log/log.h"
#include "games/bof3/extended_state.h"
#include "games/bof3/runtime_lifecycle.h"
#include "sdk/runtime/images.h"
#include "sdk/runtime/overlay_registry.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>

namespace
{
bof3::EmiLoader* s_active_loader = nullptr;

bof3::EmiLoader& DefaultLoader()
{
    static bof3::EmiLoader s_default;
    return s_default;
}

bool TransferCoversCode(const runtime::ProgramImage& image, std::uint32_t destination,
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

namespace bof3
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

void EmiLoader::OnNextEntry(std::uint32_t emi_slot, std::uint8_t entry_slot) noexcept
{
    m_pending_emi_slot = static_cast<std::int32_t>(emi_slot);
    m_pending_entry_slot = static_cast<std::int32_t>(entry_slot);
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
        m_pending_emi_slot = -1;
        m_pending_entry_slot = -1;
        m_registry->SetPendingTransferImage(std::nullopt);
        m_registry->NotifyChanged();
    }
    return 0;
}

void EmiLoader::SelectEntryCandidate(std::uint32_t load_arg, std::uint32_t first_word,
                                     std::uint32_t bytes_left)
{
    const std::int32_t pending_emi = std::exchange(m_pending_emi_slot, -1);
    const std::int32_t pending_entry = std::exchange(m_pending_entry_slot, -1);
    const runtime::ProgramImage* candidate = nullptr;
    if (pending_emi >= 0 && pending_entry > 0)
    {
        candidate = m_registry->FindByEmi1Based(pending_emi, pending_entry);
    }
    if (candidate == nullptr)
    {
        candidate = m_registry->Find(load_arg, first_word);
    }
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

bool EmiLoader::Install(runtime::OverlayRegistry& registry, psx::IDiscSource& disc,
                        const EmiLoaderBindings& bindings)
{
    disc.BindSlotLbas({bindings.slot_lbas, bindings.slot_count});

    m_registry = &registry;
    m_bindings = bindings;
    const runtime::ProgramImage* exe = registry.Named(bindings.exe_image_name);
    if (exe == nullptr)
    {
        core::Log::Error("game",
                         "the image table has no \"{}\"; this is not the supported disc version",
                         bindings.exe_image_name);
        return false;
    }

    m_entry_image = nullptr;
    registry.SetPendingTransferImage(std::nullopt);
    ActiveLifecycleRegistry().Register("extended_state",
                                       {.on_state_restored = &ResetExtendedState});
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
    m_pending_entry_slot = -1;
    if (m_registry != nullptr)
    {
        m_registry->SetPendingTransferImage(std::nullopt);
    }
}

bool InstallEmiLoader(runtime::OverlayRegistry& registry, psx::IDiscSource& disc,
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
    ActiveLifecycleRegistry().Dispatch(LifecycleEvent::StateRestored);
}

}
