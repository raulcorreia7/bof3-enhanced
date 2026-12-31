#include "compat/psx/kernel/vsync.h"
#include "compat/psx/pad/pad_bits.h"
#include "compat/psx/state/snapshot.h"
#include "engine/core/fs/fs.h"
#include "engine/core/log/log.h"
#include "engine/core/memory/arena.h"
#include "engine/core/memory/raii.h"
#include "engine/core/memory/scratch_arena.h"
#include "engine/diagnostics/crash.h"
#include "engine/io/worker.h"
#include "engine/platform/audio/null_audio.h"
#include "engine/platform/os/os.h"
#include "engine/platform/video/video.h"
#include "engine/platform/window/host.h"
#include "engine/rewind/rewind.h"
#include "engine/runtime/machine.h"
#include "engine/saves/saves.h"
#include "engine/settings/options.h"
#include "engine/ui/screens/internal.h"
#include "engine/ui/screens/overlay.h"
#include "engine/ui/screens/views.h"
#include "engine/ui/toolkit/backend.h"
#include "engine/ui/toolkit/draw_backend.h"
#include "engine/ui/toolkit/nav_input.h"
#include "engine/ui/toolkit/theme.h"
#include "sdk/runtime/game.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ui::detail
{
using namespace runtime;

namespace
{
constexpr std::uint64_t kRewindCaptureIntervalVBlanks = 180U;
constexpr int kTmYearBase = 1900;
constexpr std::size_t kRgbBpp = 3U;
constexpr std::size_t kRgbaBpp = 4U;
constexpr std::uint8_t kOpaqueAlpha = 0xFFU;
constexpr std::uint64_t kSaveSlotWaitNs = 8'000'000'000U;
constexpr std::uint64_t kLoadSlotWaitNs = 60'000'000'000U;
constexpr std::uint32_t kCardSaveSettleMaxVBlanks = 600U;
constexpr std::uint32_t kCardSaveCancelPeriod = 8U;
constexpr std::uint32_t kCardSaveCancelHold = 4U;

runtime::CardSaveReadiness QueryCardSaveReadiness(const OverlayState& ov) noexcept
{
    if (ov.cfg.host.game != nullptr && ov.cfg.host.game->card_save_readiness != nullptr)
    {
        return ov.cfg.host.game->card_save_readiness();
    }
    return runtime::CardSaveReadiness::Ready;
}

std::string_view CardSavePhaseLabel(runtime::CardSaveReadiness readiness) noexcept
{
    switch (readiness)
    {
    case runtime::CardSaveReadiness::DeferredBattle:
        return "in battle";
    case runtime::CardSaveReadiness::DeferredShop:
        return "in shop";
    case runtime::CardSaveReadiness::DeferredWorldMap:
        return "on world map";
    case runtime::CardSaveReadiness::DeferredCutscene:
        return "during cutscene";
    case runtime::CardSaveReadiness::DeferredMenu:
        return "in menu";
    case runtime::CardSaveReadiness::DeferredMinigame:
        return "in minigame";
    case runtime::CardSaveReadiness::Unavailable:
        return "not in gameplay";
    default:
        return "busy";
    }
}

bool TryOpenCardSaveNow(OverlayState& ov)
{
    if (!ov.cfg.host.open_card_save || !ov.cfg.host.open_card_save())
    {
        return false;
    }
    ov.card_save = {};
    return true;
}

void DeferCardSaveWithSuspend(OverlayState& ov, std::string_view phase)
{
    const bool can_snap = ov.cfg.host.machine == nullptr || ov.cfg.host.machine->CanSnapshot();
    const bool saved_suspend = can_snap && ov.cfg.host.save_suspend && ov.cfg.host.save_suspend();
    ov.card_save = PendingCardSave{
        .phase = CardSavePhase::Queued,
        .settle_vblanks = 0U,
        .cancel_pulse = 0U,
        .close_field_menu = false,
        .suspend_pending = !saved_suspend && static_cast<bool>(ov.cfg.host.save_suspend),
        .status_label = "Card save queued",
    };
    if (saved_suspend)
    {
        PushToast(ov, std::format("Suspend saved: card save queued ({})", phase), ui::kAccent);
    }
    else
    {
        PushToast(ov, std::format("Card save queued ({})", phase), ui::kAccent);
    }
}

enum class SlotResult : std::uint8_t
{
    Finished,
    Wait,
    Loaded,
};

void ReleaseThumbnail(ui::Backend& backend, SaveSlotCard& card)
{
    backend.DestroyTexture(card.texture);
    card.texture = ui::kInvalidTexture;
}

void RefreshThumbnail(ui::Backend& backend, SaveSlotCard& card)
{
    ReleaseThumbnail(backend, card);
    const SaveSlotSummary& sum = card.summary;
    const std::size_t pixels = static_cast<std::size_t>(sum.thumb_w) * sum.thumb_h;
    if (!sum.occupied || sum.corrupted || pixels == 0U || sum.thumb_rgb.size() < pixels * kRgbBpp)
    {
        return;
    }
    std::vector<std::uint8_t> rgba(pixels * kRgbaBpp, kOpaqueAlpha);
    for (std::size_t p = 0; p < pixels; ++p)
    {
        for (std::size_t channel = 0; channel < kRgbBpp; ++channel)
        {
            rgba[(p * kRgbaBpp) + channel] = sum.thumb_rgb[(p * kRgbBpp) + channel];
        }
    }
    card.texture = backend.CreateTextureRgba8(static_cast<int>(sum.thumb_w),
                                              static_cast<int>(sum.thumb_h), rgba);
}

std::vector<std::uint8_t> CaptureSaveThumbnail()
{
    int cap_w = 0;
    int cap_h = 0;
    const core::memory::UniqueMalloc<unsigned char> raw(
        platform::gfx::AllocCapturedFrame(cap_w, cap_h));
    if (!raw)
    {
        return {};
    }
    const std::span<const std::uint8_t> rgb(
        raw.get(), static_cast<std::size_t>(cap_w) * static_cast<std::size_t>(cap_h) * kRgbBpp);
    return DownscaleRgb24(rgb, cap_w, cap_h, kSaveThumbWidth, kSaveThumbHeight);
}

psx::SnapshotError SerializeSaveSlot(OverlayState& ov, const SnapshotSlotMeta& meta,
                                     std::vector<std::uint8_t>& out)
{
    const core::memory::ScopedScratch scratch;
    std::span<const std::uint8_t> raw_snapshot;
    if (const auto err = ov.cfg.host.machine->SnapshotToArena(scratch.Get(), raw_snapshot);
        err != psx::SnapshotError::Ok)
    {
        return err;
    }
    if (const auto err = AttachSlotMeta(raw_snapshot, meta, out); err != psx::SnapshotError::Ok)
    {
        return err;
    }
    if (ov.cfg.host.save_envelope)
    {
        std::vector<std::uint8_t> wrapped;
        if (const auto err = AttachSaveEnvelope(out, ov.cfg.host.save_envelope(), wrapped);
            err != psx::SnapshotError::Ok)
        {
            return err;
        }
        out = std::move(wrapped);
    }
    return psx::SnapshotError::Ok;
}

std::string_view SnapshotFailureReason(psx::SnapshotError error, std::string_view boundary_hint)
{
    return error == psx::SnapshotError::NotAtBoundary ? boundary_hint
                                                      : psx::SnapshotErrorString(error);
}

void UpdateSavedSlotCard(OverlayState& ov, int slot, const SnapshotSlotMeta& meta,
                         std::vector<std::uint8_t> thumb)
{
    const auto idx = static_cast<std::size_t>(slot - 1);
    ov.slots[idx].summary = SaveSlotSummary{.slot = slot,
                                            .occupied = true,
                                            .corrupted = false,
                                            .frame = meta.frame,
                                            .timestamp_sec = meta.timestamp_sec,
                                            .thumb_w = meta.thumb_w,
                                            .thumb_h = meta.thumb_h,
                                            .thumb_rgb = std::move(thumb)};
    ov.slot_dirty[idx] = true;
}

void NotifyLoadedSlot(OverlayState& ov, int slot, const std::filesystem::path& path,
                      std::span<const std::uint8_t> snapshot)
{
    if (ov.cfg.host.save_envelope)
    {
        SaveStateEnvelope saved;
        const SaveEnvelopeStatus env_status = ReadSaveEnvelope(snapshot, saved);
        if (env_status == SaveEnvelopeStatus::Invalid)
        {
            core::Log::Warn("state", "slot {} has invalid metadata envelope", slot);
            PushToast(ov, std::format("Loaded Slot {}: save metadata invalid", slot), ui::kDanger);
            return;
        }
        if (env_status == SaveEnvelopeStatus::Match)
        {
            if (ov.cfg.host.restore_save_envelope)
            {
                ov.cfg.host.restore_save_envelope(saved);
            }
            const SaveEnvelopeCheck check = CompareSaveEnvelope(saved, ov.cfg.host.save_envelope());
            if (check.status == SaveEnvelopeStatus::Mismatch)
            {
                core::Log::Warn("state", "slot {}: {}", slot, check.warning);
                PushToast(ov, std::format("Loaded Slot {}: {}", slot, check.warning), ui::kDanger);
                return;
            }
        }
    }
    const auto manifest = ov.cfg.mods.manifest ? ov.cfg.mods.manifest() : std::string{};
    switch (CheckSaveSlotModManifest(path, snapshot, manifest))
    {
    case SaveSlotModManifestStatus::Match:
        PushToast(ov, std::format("Loaded State: Slot {}", slot), ui::kAccent);
        break;
    case SaveSlotModManifestStatus::Mismatch:
        PushToast(ov, std::format("Loaded Slot {}: active mods differ from save", slot),
                  ui::kDanger);
        break;
    case SaveSlotModManifestStatus::Unverified:
        PushToast(ov, std::format("Loaded Slot {}: mod manifest could not be verified", slot),
                  ui::kDanger);
        break;
    case SaveSlotModManifestStatus::Unreadable:
        PushToast(ov, std::format("Loaded Slot {}: mod manifest unreadable", slot), ui::kDanger);
        break;
    }
}

void WriteScreenshotPNG(const std::filesystem::path& path, int width, int height,
                        std::vector<std::uint8_t> pixels)
{
    const bool ok = core::fs::EnsureParentDir(path) &&
                    platform::SaveRgb24PNG(path, pixels, width, 0, 0, width, height);
    if (ok)
    {
        core::Log::Info("video", "saved screenshot \"{}\"", path.string());
    }
    else
    {
        core::Log::Warn("video", "failed to save screenshot \"{}\"", path.string());
    }
}

void FlushDiskWorker(const OverlayState& ov)
{
    if (ov.cfg.host.disk_worker != nullptr)
    {
        ov.cfg.host.disk_worker->Flush();
    }
}

void MarkTimelineRestored(const OverlayState& ov) noexcept
{
    if (CrashReporter* reporter =
            ov.cfg.host.crash_reporter ? ov.cfg.host.crash_reporter() : nullptr;
        reporter != nullptr)
    {
        reporter->MarkRestoredTimeline();
    }
}

bool PreviewRewindCursor(OverlayState& ov, std::size_t cursor)
{
    const runtime::RewindBuffer* rewind = ActiveRewind(ov);
    std::uint64_t vsync = 0;
    std::vector<std::uint8_t> bytes;
    if (ov.cfg.host.machine == nullptr || rewind == nullptr ||
        !rewind->PeekAt(cursor, vsync, bytes) ||
        !PreviewSnapshotVisuals(bytes, platform::gfx::DefaultVideo()))
    {
        PushToast(ov, "Failed to preview rewind snapshot", ui::kDanger);
        return false;
    }
    ov.rewind_cursor = cursor;
    return true;
}

void FinalizeRestoredState(OverlayState& ov)
{
    SyncRestoredRng(*ov.cfg.host.machine, ov.cfg.host.settings, ov.cfg.host.vanilla);
    MarkTimelineRestored(ov);
    if (ov.cfg.host.settings != nullptr)
    {
        ApplyOverlayRuntimeSettings(ov);
    }
    if (ov.cfg.host.audio != nullptr)
    {
        ov.cfg.host.audio->Flush();
        ov.cfg.host.audio->ArmSmoothRamp();
    }
}

void ConfirmRewindBar(OverlayState& ov)
{
    runtime::RewindBuffer* rewind = ActiveRewind(ov);
    if (ov.cfg.host.machine == nullptr || rewind == nullptr || rewind->Size() == 0U)
    {
        CancelRewindBar(ov);
        return;
    }
    std::uint64_t vsync = 0;
    std::vector<std::uint8_t> bytes;
    if (!rewind->PeekAt(ov.rewind_cursor, vsync, bytes) ||
        ov.cfg.host.machine->Restore(bytes, /*preserve_memcards=*/true) != psx::SnapshotError::Ok)
    {
        if (!ov.cfg.host.machine->IsRunning())
        {
            ov.rewind_cancel.reset();
            CloseAllMenus(ov);
            PushToast(ov, "Rewind failed after state change: restart required", ui::kDanger);
            return;
        }
        PushToast(ov, "Failed to restore rewind snapshot", ui::kDanger);
        CancelRewindBar(ov);
        return;
    }
    FinalizeRestoredState(ov);
    const std::uint64_t cancel_vsync = ov.rewind_cancel ? ov.rewind_cancel->vsync : 0U;
    const auto newest_vsync =
        std::max(cancel_vsync, rewind->VSyncAt(rewind->Size() - 1U).value_or(vsync));
    const float rewound_sec = VBlankSpanSeconds(vsync, newest_vsync);
    rewind->TruncateTo(ov.rewind_cursor + 1U);
    ov.last_rewind_vsync = vsync;
    ov.last_rewind_sites = ov.cfg.host.machine->CurrentResumeSites();
    ov.rewind_cancel.reset();
    CloseAllMenus(ov);
    PushToast(ov, std::format("Rewound -{:.1f}s", rewound_sec), ui::kAccent);
}

void UpdateRewindScrubInput(OverlayState& ov)
{
    if (ov.mode != OverlayMode::RewindBar)
    {
        return;
    }
    const std::size_t count = RewindFrameCount(ov);
    if (count == 0U)
    {
        CancelRewindBar(ov);
        return;
    }
    ov.rewind_cursor = std::min(ov.rewind_cursor, count - 1U);
    const auto has = [&ov](ui::NavKey k) { return (ov.nav_fired & ui::Bit(k)) != 0U; };
    std::size_t cursor = ov.rewind_cursor;
    if (cursor > 0U && (has(ui::NavKey::Left) || has(ui::NavKey::TabPrev)))
    {
        --cursor;
    }
    if (cursor < count - 1U && (has(ui::NavKey::Right) || has(ui::NavKey::TabNext)))
    {
        ++cursor;
    }
    if (cursor != ov.rewind_cursor && !PreviewRewindCursor(ov, cursor))
    {
        return;
    }
    if (has(ui::NavKey::Confirm))
    {
        ConfirmRewindBar(ov);
    }
    else if (has(ui::NavKey::Back))
    {
        CancelRewindBar(ov);
    }
}

}

void ReleaseSlotTextures(OverlayState& ov)
{
    if (ov.active_backend == nullptr)
    {
        return;
    }
    for (SaveSlotCard& card : ov.slots)
    {
        ReleaseThumbnail(*ov.active_backend, card);
    }
    ov.slot_dirty.fill(true);
}

void RefreshSlotSummaries(OverlayState& ov)
{
    FlushDiskWorker(ov);
    const std::filesystem::path& dir = OverlayDataDir(ov);
    for (int i = 0; i < kSaveStateSlotCount; ++i)
    {
        const int slot = i + 1;
        const auto idx = static_cast<std::size_t>(i);
        ov.slots[idx].summary = InspectSaveSlotFile(SaveStatePath(dir, slot), slot);
        ov.slot_dirty[idx] = true;
    }
}

void RefreshDirtyThumbnails(OverlayState& ov)
{
    if (ov.active_backend == nullptr)
    {
        return;
    }
    for (std::size_t i = 0; i < ov.slots.size(); ++i)
    {
        if (ov.slot_dirty[i])
        {
            ov.slot_dirty[i] = false;
            RefreshThumbnail(*ov.active_backend, ov.slots[i]);
        }
    }
}

namespace
{
SlotResult SaveSlotNow(OverlayState& ov, int slot)
{
    std::vector<std::uint8_t> thumb = CaptureSaveThumbnail();
    const std::int64_t now_sec = core::os::WallClockSecondsPlatform();
    SnapshotSlotMeta meta{
        .frame = static_cast<std::uint32_t>(ov.cfg.host.machine->FrameCount()),
        .timestamp_sec = now_sec,
        .thumb_w = thumb.empty() ? 0U : kSaveThumbWidth,
        .thumb_h = thumb.empty() ? 0U : kSaveThumbHeight,
        .thumb_rgb = thumb,
    };
    std::vector<std::uint8_t> serialized;
    if (const psx::SnapshotError err = SerializeSaveSlot(ov, meta, serialized);
        err != psx::SnapshotError::Ok)
    {
        if (err == psx::SnapshotError::NotAtBoundary)
        {
            return SlotResult::Wait;
        }
        PushToast(ov, std::format("Save Slot {} failed: {}", slot, psx::SnapshotErrorString(err)),
                  ui::kDanger);
        return SlotResult::Finished;
    }
    const auto path = SaveStatePath(OverlayDataDir(ov), slot);
    std::string write_err;
    const auto manifest = ov.cfg.mods.manifest ? ov.cfg.mods.manifest() : std::string{};
    // A user-requested save must report the actual atomic write result, not queue acceptance.
    FlushDiskWorker(ov);
    const auto result =
        WriteSaveSlotWithModManifest(path, std::move(serialized), manifest, write_err);
    if (result == SaveSlotWriteStatus::SnapshotFailed)
    {
        PushToast(ov, std::format("Save Slot {} failed: {}", slot, write_err), ui::kDanger);
        return SlotResult::Finished;
    }
    UpdateSavedSlotCard(ov, slot, meta, std::move(thumb));
    if (result == SaveSlotWriteStatus::ManifestFailed)
    {
        core::Log::Warn("state", "could not update mod manifest for \"{}\": {}", path.string(),
                        write_err);
        PushToast(ov, std::format("Saved Slot {}: mod manifest update failed", slot), ui::kDanger);
        return SlotResult::Finished;
    }
    PushToast(ov, std::format("Saved State: Slot {}", slot), ui::kAccent);
    return SlotResult::Finished;
}

std::optional<std::vector<std::uint8_t>> ReadSlotForLoad(OverlayState& ov,
                                                         PendingSlotOperation& operation,
                                                         const std::filesystem::path& path)
{
    if (operation.snapshot)
    {
        return std::move(operation.snapshot->bytes);
    }
    FlushDiskWorker(ov);
    std::string err;
    auto file = core::fs::ReadFileBytes(path, &err);
    if (!file)
    {
        PushToast(
            ov,
            std::format("Slot {} unreadable: {}", operation.slot, err.empty() ? "not found" : err),
            ui::kDanger);
    }
    return file;
}

void FinishSlotLoad(OverlayState& ov, int slot, const std::filesystem::path& path,
                    std::span<const std::uint8_t> bytes)
{
    auto& machine = *ov.cfg.host.machine;
    ov.active_slot = slot;
    FinalizeRestoredState(ov);
    ClearRewindHistory(ov, machine.VSync());
    CloseAllMenus(ov);
    NotifyLoadedSlot(ov, slot, path, bytes);
}

SlotResult LoadSlotNow(OverlayState& ov, PendingSlotOperation& operation)
{
    auto& machine = *ov.cfg.host.machine;
    if (operation.snapshot && !machine.CanResume(*operation.snapshot))
    {
        return SlotResult::Wait;
    }
    const int slot = operation.slot;
    const auto path = SaveStatePath(OverlayDataDir(ov), slot);
    auto bytes = ReadSlotForLoad(ov, operation, path);
    if (!bytes)
    {
        return SlotResult::Finished;
    }
    if (const psx::SnapshotError error = machine.Restore(*bytes, /*preserve_memcards=*/true);
        error != psx::SnapshotError::Ok)
    {
        if (error == psx::SnapshotError::NotAtBoundary)
        {
            if (auto prepared = machine.PrepareStartSnapshot(std::move(*bytes)))
            {
                operation.snapshot = std::make_unique<runtime::StartSnapshot>(std::move(*prepared));
                return SlotResult::Wait;
            }
        }
        const auto reason = SnapshotFailureReason(error, "Enter the game mode where you saved");
        PushToast(ov, std::format("Load Slot {} failed: {}", slot, reason), ui::kDanger);
        return SlotResult::Finished;
    }
    FinishSlotLoad(ov, slot, path, *bytes);
    return SlotResult::Loaded;
}

void QueueSlotOperation(OverlayState& ov, int slot, bool load)
{
    if (ov.cfg.host.machine != nullptr && slot >= 1 && slot <= kSaveStateSlotCount)
    {
        ov.slot_operation.emplace(slot, load);
    }
}
} // namespace

} // namespace ui::detail

namespace ui
{
PendingSlotOperation::PendingSlotOperation() = default;

PendingSlotOperation::PendingSlotOperation(int slot_id, bool is_load) : slot(slot_id), load(is_load)
{
}

PendingSlotOperation::~PendingSlotOperation() = default;
PendingSlotOperation::PendingSlotOperation(PendingSlotOperation&&) noexcept = default;
PendingSlotOperation& PendingSlotOperation::operator=(PendingSlotOperation&&) noexcept = default;
} // namespace ui

namespace ui::detail
{

void DoSaveSlot(OverlayState& ov, int slot)
{
    if (AssistsLocked(ov))
    {
        PushToast(ov,
                  ov.cfg.host.vanilla ? "Save states are unavailable in vanilla mode"
                                      : "Save states are disabled in Hardcore mode",
                  ui::kAccent);
        return;
    }
    QueueSlotOperation(ov, slot, false);
}

void DoLoadSlot(OverlayState& ov, int slot)
{
    if (AssistsLocked(ov))
    {
        PushToast(ov,
                  ov.cfg.host.vanilla ? "Save states are unavailable in vanilla mode"
                                      : "Save states are disabled in Hardcore mode",
                  ui::kAccent);
        return;
    }
    QueueSlotOperation(ov, slot, true);
}

bool ProcessPendingSlot(OverlayState& ov, std::uint64_t now_ns)
{
    if (!ov.slot_operation || ov.cfg.host.machine == nullptr)
    {
        return false;
    }
    auto& operation = *ov.slot_operation;
    const std::string_view action = operation.load ? "Load" : "Save";
    if (operation.deadline_ns != 0U && now_ns >= operation.deadline_ns)
    {
        PushToast(ov,
                  std::format("{} Slot {} timed out waiting for a compatible frame", action,
                              operation.slot),
                  ui::kDanger);
        ov.slot_operation.reset();
        return false;
    }
    auto result = SlotResult::Wait;
    if (ov.cfg.host.machine->CanSnapshot())
    {
        result = operation.load ? LoadSlotNow(ov, operation) : SaveSlotNow(ov, operation.slot);
    }
    if (result != SlotResult::Wait)
    {
        ov.slot_operation.reset();
        return result == SlotResult::Loaded;
    }
    if (operation.deadline_ns == 0U)
    {
        operation.deadline_ns = now_ns + (operation.load ? kLoadSlotWaitNs : kSaveSlotWaitNs);
        CloseAllMenus(ov);
        PushToast(ov, std::format("{} Slot {} waiting for gameplay. Open menu to cancel.", action,
                                  operation.slot));
    }
    return false;
}

void CancelWaitingSlotOperation(OverlayState& ov, OverlayMode next)
{
    if (ov.mode != OverlayMode::Hidden || next == OverlayMode::Hidden)
    {
        return;
    }
    if (ov.card_save.phase == CardSavePhase::Settling)
    {
        CancelPendingCardSave(ov);
        PushToast(ov, "Card save canceled");
    }
    if (ov.slot_operation && ov.slot_operation->deadline_ns != 0U)
    {
        const std::string_view action = ov.slot_operation->load ? "Load" : "Save";
        const int slot = ov.slot_operation->slot;
        ov.slot_operation.reset();
        PushToast(ov, std::format("{} Slot {} canceled", action, slot));
    }
}

void CancelPendingCardSave(OverlayState& ov)
{
    ov.card_save = {};
}

void RequestCardSave(OverlayState& ov)
{
    if (AssistsLocked(ov))
    {
        PushToast(ov, ov.cfg.host.vanilla ? "Save to Card is unavailable in vanilla mode."
                                          : "Save to Card is disabled in Hardcore mode.");
        return;
    }
    if (!ov.cfg.host.open_card_save)
    {
        PushToast(ov, "Save to Card is currently unavailable.");
        return;
    }
    if (ov.card_save.phase != CardSavePhase::Idle)
    {
        CancelPendingCardSave(ov);
        PushToast(ov, "Queued card save canceled");
        return;
    }
    CloseAllMenus(ov);
    const runtime::CardSaveReadiness readiness = QueryCardSaveReadiness(ov);
    const bool can_snap = ov.cfg.host.machine == nullptr || ov.cfg.host.machine->CanSnapshot();
    if (readiness == runtime::CardSaveReadiness::Ready && can_snap && TryOpenCardSaveNow(ov))
    {
        return;
    }
    if (readiness == runtime::CardSaveReadiness::SettleNeutral ||
        readiness == runtime::CardSaveReadiness::CloseFieldMenu ||
        (readiness == runtime::CardSaveReadiness::Ready && !can_snap))
    {
        ov.card_save = PendingCardSave{
            .phase = CardSavePhase::Settling,
            .settle_vblanks = kCardSaveSettleMaxVBlanks,
            .cancel_pulse = 0U,
            .close_field_menu = readiness == runtime::CardSaveReadiness::CloseFieldMenu,
            .suspend_pending = false,
            .status_label = "Preparing card save...",
        };
        PushToast(ov, "Preparing card save...", ui::kAccent);
        return;
    }
    DeferCardSaveWithSuspend(ov, CardSavePhaseLabel(readiness));
}

namespace
{
bool IsSettleableReadiness(runtime::CardSaveReadiness readiness, bool can_snap) noexcept
{
    return readiness == runtime::CardSaveReadiness::SettleNeutral ||
           readiness == runtime::CardSaveReadiness::CloseFieldMenu ||
           (readiness == runtime::CardSaveReadiness::Ready && !can_snap);
}

void StepSettlingCardSave(OverlayState& ov, runtime::CardSaveReadiness readiness, bool can_snap)
{
    if (ov.mode != OverlayMode::Hidden)
    {
        CancelPendingCardSave(ov);
        PushToast(ov, "Card save canceled");
        return;
    }
    if (readiness == runtime::CardSaveReadiness::Ready && can_snap && TryOpenCardSaveNow(ov))
    {
        return;
    }
    if (IsSettleableReadiness(readiness, can_snap))
    {
        ov.card_save.close_field_menu = readiness == runtime::CardSaveReadiness::CloseFieldMenu;
        if (ov.card_save.settle_vblanks > 0U)
        {
            --ov.card_save.settle_vblanks;
            return;
        }
        DeferCardSaveWithSuspend(ov, "busy");
        return;
    }
    DeferCardSaveWithSuspend(ov, CardSavePhaseLabel(readiness));
}

void StepQueuedCardSave(OverlayState& ov, runtime::CardSaveReadiness readiness, bool can_snap)
{
    if (ov.card_save.suspend_pending && can_snap && ov.cfg.host.save_suspend &&
        ov.cfg.host.save_suspend())
    {
        ov.card_save.suspend_pending = false;
    }
    if (ov.mode == OverlayMode::Hidden && can_snap &&
        readiness == runtime::CardSaveReadiness::Ready && TryOpenCardSaveNow(ov))
    {
        PushToast(ov, "Save menu opened", ui::kAccent);
    }
}
}

void StepPendingCardSave(OverlayState& ov)
{
    if (ov.card_save.phase == CardSavePhase::Idle)
    {
        return;
    }
    const bool can_snap = ov.cfg.host.machine == nullptr || ov.cfg.host.machine->CanSnapshot();
    const runtime::CardSaveReadiness readiness = QueryCardSaveReadiness(ov);
    if (ov.card_save.phase == CardSavePhase::Settling)
    {
        StepSettlingCardSave(ov, readiness, can_snap);
        return;
    }
    StepQueuedCardSave(ov, readiness, can_snap);
}

std::uint16_t ResolveCardSaveCancelMask(const OverlayState& ov) noexcept
{
    if (ov.cfg.host.game != nullptr && ov.cfg.host.game->gameplay.read_action_mask != nullptr)
    {
        if (const std::uint16_t mask =
                ov.cfg.host.game->gameplay.read_action_mask(runtime::GameInputAction::Cancel);
            mask != 0U)
        {
            return mask;
        }
    }
    return psx::detail::kTriangle;
}

bool ApplyCardSavePad(OverlayState& ov, std::uint16_t& pad_port1) noexcept
{
    if (ov.card_save.phase != CardSavePhase::Settling)
    {
        return false;
    }
    if (ov.card_save.close_field_menu)
    {
        const std::uint32_t tick = ov.card_save.cancel_pulse++;
        pad_port1 = (tick % kCardSaveCancelPeriod) < kCardSaveCancelHold
                        ? ResolveCardSaveCancelMask(ov)
                        : 0U;
    }
    else
    {
        ov.card_save.cancel_pulse = 0U;
        pad_port1 = 0U;
    }
    return true;
}

void DoDeleteSlot(OverlayState& ov, int slot)
{
    if (slot < 1 || slot > kSaveStateSlotCount)
    {
        return;
    }
    if (ov.slot_operation && ov.slot_operation->slot == slot)
    {
        ov.slot_operation.reset();
    }
    FlushDiskWorker(ov);
    const auto path = SaveStatePath(OverlayDataDir(ov), slot);
    if (DeleteSaveSlotFile(path))
    {
        const auto idx = static_cast<std::size_t>(slot - 1);
        ov.slots[idx].summary = SaveSlotSummary{.slot = slot};
        ov.slot_dirty[idx] = true;
        PushToast(ov, std::format("Deleted Slot {}", slot), ui::kAccent);
    }
}

void DoScreenshot(OverlayState& ov)
{
    const std::filesystem::path& dir = OverlayDataDir(ov);
    if (dir.empty())
    {
        PushToast(ov, "Screenshot unavailable in memory-only mode", ui::kAccent);
        return;
    }
    int width = 0;
    int height = 0;
    const core::memory::UniqueMalloc<unsigned char> rgb(
        platform::gfx::AllocCapturedCompositeFrame(width, height));
    if (!rgb)
    {
        PushToast(ov, "Screenshot capture failed", ui::kDanger);
        return;
    }
    const std::size_t byte_count =
        static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * kRgbBpp;
    std::vector<std::uint8_t> pixels(rgb.get(), rgb.get() + byte_count);
    const auto now = static_cast<std::time_t>(core::os::WallClockSecondsPlatform());
    std::tm tm_val{};
    (void)core::os::LocalTimePlatform(now, tm_val);
    const std::string_view prefix =
        (ov.cfg.host.game != nullptr && ov.cfg.host.game->config_name != nullptr &&
         ov.cfg.host.game->config_name[0] != '\0')
            ? std::string_view(ov.cfg.host.game->config_name)
            : std::string_view("shot");
    const std::string name = std::format(
        "{}_{:04d}{:02d}{:02d}_{:02d}{:02d}{:02d}.png", prefix, tm_val.tm_year + kTmYearBase,
        tm_val.tm_mon + 1, tm_val.tm_mday, tm_val.tm_hour, tm_val.tm_min, tm_val.tm_sec);
    const std::filesystem::path path = dir / "screenshots" / name;
    if (ov.cfg.host.disk_worker == nullptr)
    {
        WriteScreenshotPNG(path, width, height, std::move(pixels));
        PushToast(ov, std::format("Screenshot saved ({})", name), ui::kAccent);
        return;
    }
    if (ov.cfg.host.disk_worker->EnqueueTask(
            [path, width, height, px = std::move(pixels)]() mutable
            { WriteScreenshotPNG(path, width, height, std::move(px)); }))
    {
        PushToast(ov, std::format("Screenshot saved ({})", name), ui::kAccent);
    }
    else
    {
        PushToast(ov, "Failed to queue screenshot", ui::kDanger);
    }
}

void OpenRewindBar(OverlayState& ov)
{
    if (ov.mode == OverlayMode::RewindBar)
    {
        return;
    }
    if (AssistsLocked(ov))
    {
        PushToast(ov,
                  ov.cfg.host.vanilla ? "Rewind is unavailable in vanilla mode"
                                      : "Rewind is disabled in Hardcore mode",
                  ui::kAccent);
        return;
    }
    if (ov.cfg.host.settings == nullptr || !ov.cfg.host.settings->rewind_enabled)
    {
        PushToast(ov, "Rewind is off (enable in Gameplay > Autosave & Rewind)", ui::kAccent);
        return;
    }
    if (ov.cfg.host.machine == nullptr || RewindFrameCount(ov) == 0U)
    {
        PushToast(ov, "Rewind buffer is empty", ui::kAccent);
        return;
    }
    RewindCancelPreview preview{.vsync = ov.cfg.host.machine->VSync(), .snap = {}};
    if (ov.cfg.host.machine->Snapshot(preview.snap) != psx::SnapshotError::Ok)
    {
        ov.rewind_cancel.reset();
        PushToast(ov, "Cannot open rewind at this frame", ui::kDanger);
        return;
    }
    ov.rewind_cancel = std::move(preview);
    if (!PreviewRewindCursor(ov, RewindFrameCount(ov) - 1U))
    {
        CancelRewindBar(ov);
        return;
    }
    SetMode(ov, OverlayMode::RewindBar);
}

void DiscardRewindCancelPreview(OverlayState& ov)
{
    if (ov.cfg.host.machine != nullptr && ov.rewind_cancel &&
        !PreviewSnapshotVisuals(ov.rewind_cancel->snap, platform::gfx::DefaultVideo()))
    {
        PushToast(ov, "Failed to restore rewind preview", ui::kDanger);
    }
    ov.rewind_cancel.reset();
}

void CancelRewindBar(OverlayState& ov)
{
    DiscardRewindCancelPreview(ov);
    CloseAllMenus(ov);
}

void ClearRewindHistory(OverlayState& ov, std::uint64_t current_vsync)
{
    if (runtime::RewindBuffer* rewind = ActiveRewind(ov); rewind != nullptr)
    {
        rewind->Clear();
    }
    ov.last_rewind_vsync = current_vsync;
    ov.last_rewind_sites.reset();
    ov.rewind_cancel.reset();
}

RewindBarViewData RewindView(OverlayState& ov)
{
    RewindBarViewData bar;
    UpdateRewindScrubInput(ov);
    const runtime::RewindBuffer* rewind = ActiveRewind(ov);
    if (ov.mode != OverlayMode::RewindBar || rewind == nullptr)
    {
        return bar;
    }
    const std::size_t n = rewind->Size();
    if (n == 0U)
    {
        CancelRewindBar(ov);
        return bar;
    }
    ov.rewind_cursor = std::min(ov.rewind_cursor, n - 1U);
    const auto cur_vsync = rewind->VSyncAt(ov.rewind_cursor).value_or(0U);
    const std::uint64_t cancel_vsync = ov.rewind_cancel ? ov.rewind_cancel->vsync : 0U;
    const auto newest_vsync = std::max(cancel_vsync, rewind->VSyncAt(n - 1U).value_or(cur_vsync));
    const auto oldest_vsync = rewind->VSyncAt(0U).value_or(newest_vsync);
    bar.frame_count = n;
    bar.cursor = ov.rewind_cursor;
    bar.buffered_seconds = VBlankSpanSeconds(oldest_vsync, newest_vsync);
    bar.offset_seconds = VBlankSpanSeconds(cur_vsync, newest_vsync);
    return bar;
}

void ApplyRewindView(OverlayState& ov, const RewindBarViewData& bar)
{
    if (bar.changed && !PreviewRewindCursor(ov, bar.cursor))
    {
        return;
    }
    if (bar.confirm)
    {
        ConfirmRewindBar(ov);
    }
    else if (bar.cancel)
    {
        CancelRewindBar(ov);
    }
}

float VBlankSpanSeconds(std::uint64_t from, std::uint64_t to) noexcept
{
    const float hz = psx::IsPalVideoMode() ? kPalVBlankHz : kNtscVBlankHz;
    return to > from ? static_cast<float>(to - from) / hz : 0.0F;
}

runtime::RewindBuffer* ActiveRewind(const OverlayState& ov) noexcept
{
    return ov.cfg.host.rewind_buffer ? ov.cfg.host.rewind_buffer() : nullptr;
}

std::size_t RewindFrameCount(const OverlayState& ov) noexcept
{
    const runtime::RewindBuffer* rewind = ActiveRewind(ov);
    return rewind != nullptr ? rewind->Size() : 0U;
}

float RewindBufferedSeconds(const OverlayState& ov) noexcept
{
    const runtime::RewindBuffer* rewind = ActiveRewind(ov);
    const std::size_t n = rewind != nullptr ? rewind->Size() : 0U;
    if (n == 0U)
    {
        return 0.0F;
    }
    const auto oldest = rewind->VSyncAt(0U).value_or(0U);
    if (n == 1U)
    {
        if (ov.cfg.host.machine == nullptr)
        {
            return 0.0F;
        }
        return VBlankSpanSeconds(oldest, std::max(oldest, ov.cfg.host.machine->VSync()));
    }
    return VBlankSpanSeconds(oldest, rewind->VSyncAt(n - 1U).value_or(oldest));
}

void MaybeCaptureRewindSnapshot(OverlayState& ov)
{
    runtime::RewindBuffer* rewind = ActiveRewind(ov);
    if (AssistsLocked(ov) || ov.cfg.host.machine == nullptr || ov.cfg.host.settings == nullptr ||
        rewind == nullptr || !ov.cfg.host.settings->rewind_enabled ||
        ov.mode != OverlayMode::Hidden)
    {
        return;
    }
    const std::uint64_t vsync = ov.cfg.host.machine->VSync();
    ov.last_rewind_vsync = std::min(ov.last_rewind_vsync, vsync);
    if (vsync < ov.last_rewind_vsync + kRewindCaptureIntervalVBlanks ||
        !ov.cfg.host.machine->CanSnapshot())
    {
        return;
    }
    const auto cur_sites = ov.cfg.host.machine->CurrentResumeSites();
    if (ov.last_rewind_sites && !ov.cfg.host.machine->CanResume(*ov.last_rewind_sites))
    {
        rewind->Clear();
    }
    if (rewind->MemoryBudgetBytes() == 0U)
    {
        return;
    }
    runtime::RewindBuffer::CaptureBuffer capture =
        rewind->AcquireCaptureBuffer(runtime::kMaxSnapshotWriteBytes);
    core::memory::Arena capture_arena(reinterpret_cast<std::byte*>(capture.data.get()),
                                      capture.capacity);
    std::span<const std::uint8_t> snap;
    if (ov.cfg.host.machine->SnapshotToArena(capture_arena, snap, true) == psx::SnapshotError::Ok &&
        snap.data() == capture.data.get())
    {
        capture.size = snap.size();
        (void)rewind->TryPushOwned(vsync, std::move(capture));
        ov.last_rewind_vsync = vsync;
        ov.last_rewind_sites = cur_sites;
    }
    else
    {
        rewind->ReleaseCaptureBuffer(std::move(capture));
    }
}

}
