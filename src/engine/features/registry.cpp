#include "engine/features/registry.h"

#include "engine/core/feature_flags.h"
#include "engine/core/fs/fs.h"
#include "engine/core/log/log.h"
#include "engine/core/math/math.h"
#include "engine/diagnostics/crash.h"
#include "engine/diagnostics/metrics.h"
#include "engine/features/feature_registry.h"
#include "engine/feedback/feedback.h"
#include "engine/platform/os/os.h"
#if defined(ENGINE_HAS_SDL)
  #include "engine/feedback/visual_feedback.h"
#endif
#include "engine/io/worker.h"
#include "engine/platform/api/video_types.h"
#include "engine/rewind/rewind.h"
#include "engine/runtime/machine.h"
#include "engine/saves/saves.h"
#include "engine/settings/options.h"
#include "engine/settings/settings_table.h"
#include "sdk/runtime/feedback.h"
#include "sdk/runtime/images.h"
#include "sdk/runtime/overlay_registry.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace runtime
{
namespace
{
bool FeatureAllowed(const IFeature& feature, bool vanilla)
{
    return !vanilla || !feature.VanillaDisabled();
}
}

bool FeatureRegistry::Register(IFeature& feature)
{
    const auto name = feature.Name();
    const auto position = std::ranges::lower_bound(m_features, name, {}, &IFeature::Name);
    if (position != m_features.end() && (*position)->Name() == name)
    {
        core::Log::Warn("feature", "duplicate feature registration ignored: {}", name);
        return false;
    }
    m_features.insert(position, &feature);
    core::Log::Debug("feature", "registered {}", name);
    return true;
}

void FeatureRegistry::RebuildActiveOrdered()
{
    m_active_ordered.clear();
    m_active_ordered.reserve(m_cleanup.size());
    for (IFeature* feature : m_features)
    {
        if (std::ranges::find(m_cleanup, feature) != m_cleanup.end())
        {
            m_active_ordered.push_back(feature);
        }
    }
}

void FeatureRegistry::Track(IFeature& feature)
{
    if (std::ranges::find(m_cleanup, &feature) == m_cleanup.end())
    {
        m_cleanup.push_back(&feature);
        RebuildActiveOrdered();
    }
}

void FeatureRegistry::Stop(IFeature& feature)
{
    const auto position = std::ranges::find(m_cleanup, &feature);
    if (position != m_cleanup.end())
    {
        m_cleanup.erase(position);
        RebuildActiveOrdered();
        core::Log::Debug("feature", "stopping {}", feature.Name());
        feature.Disable();
    }
}

bool FeatureRegistry::Start(IFeature& feature, bool vanilla)
{
    if (Find(feature.Name()) != &feature || !FeatureAllowed(feature, vanilla))
    {
        return false;
    }

    m_start_failed = false;
    std::erase(m_cleanup, &feature);
    m_cleanup.push_back(&feature);
    RebuildActiveOrdered();
    if (feature.Start())
    {
        core::Log::Debug("feature", "started {} (vanilla={})", feature.Name(), vanilla);
        return true;
    }

    core::Log::Error("feature", "start failed for {}; rolling back {} active features",
                     feature.Name(), m_cleanup.size());
    m_start_failed = true;
    DisableAll();
    return false;
}

bool FeatureRegistry::EnableAll(bool vanilla)
{
    m_start_failed = false;
    return std::ranges::all_of(m_features,
                               [this, vanilla](IFeature* feature)
                               {
                                   if (FeatureAllowed(*feature, vanilla))
                                   {
                                       return Start(*feature, vanilla);
                                   }
                                   Stop(*feature);
                                   return true;
                               });
}

void FeatureRegistry::DisableAll()
{
    while (!m_cleanup.empty())
    {
        IFeature* feature = m_cleanup.back();
        m_cleanup.pop_back();
        core::Log::Debug("feature", "disabled {}", feature->Name());
        feature->Disable();
    }
    m_active_ordered.clear();
}

void FeatureRegistry::OnVBlankAll(const FeatureVBlankContext& ctx)
{
    if (m_active_ordered.empty() || m_start_failed)
    {
        return;
    }
    for (IFeature* feature : m_active_ordered)
    {
        if (feature->IsEnabled())
        {
            feature->OnVBlank(ctx);
        }
    }
}

void FeatureRegistry::OnSettingsAll(const Settings& settings, bool vanilla)
{
    if (m_start_failed)
    {
        return;
    }
    for (IFeature* feature : m_features)
    {
        if (!FeatureAllowed(*feature, vanilla))
        {
            Stop(*feature);
            continue;
        }
        Track(*feature);
        feature->OnSettings(settings);
    }
}

IFeature* FeatureRegistry::Find(std::string_view name) const noexcept
{
    const auto position = std::ranges::lower_bound(m_features, name, {}, &IFeature::Name);
    return position != m_features.end() && (*position)->Name() == name ? *position : nullptr;
}

std::size_t FeatureRegistry::EnabledCount() const noexcept
{
    std::size_t count = 0U;
    for (const IFeature* feature : m_features)
    {
        if (feature->IsEnabled())
        {
            ++count;
        }
    }
    return count;
}

std::size_t FeatureRegistry::TotalHeapBytes() const noexcept
{
    std::size_t total = 0U;
    for (const IFeature* feature : m_features)
    {
        total += feature->HeapBytes();
    }
    return total;
}

RewindSystem::~RewindSystem() = default;

void RewindSystem::Enable()
{
    if (!m_buffer)
    {
        m_buffer = std::make_unique<RewindBuffer>(m_config);
    }
}

CrashRecorderSystem::CrashRecorderSystem() = default;
CrashRecorderSystem::~CrashRecorderSystem() = default;

HudController::HudController() = default;
HudController::~HudController() = default;

bool VideoFiltersSystem::IsEnabled() const noexcept
{
    const VideoSettings& v = m_state.video;
    return v.tex_3d_filter != 0 || v.pixel_art_smoothing != 0 || v.sprite_contours ||
           v.texture_policy != 0 || v.present_shader != kDefaultOutputFilter ||
           v.post_aa_mode != 0 || v.display_effect != 0 || v.diorama_details || v.reduced_motion ||
           m_state.flash_reduction || v.radiance_cascades != 0 || v.soft_shadows != 0 ||
           v.ambient_occlusion != 0 || v.rim_lighting != 0 || v.ambient_particles != 0 ||
           v.water_effects != 0 || v.day_night_cycle != 0 || v.weather != 0 || v.color_grade != 0 ||
           v.depth_fog != 0 || v.scene_detail != 0 || v.surface_sheen != 0 || v.bloom != 0 ||
           v.depth_of_field != 0 || v.contact_shadows != 0 || v.pbr_micro_relief != 0 ||
           v.spell_impact_fx != 0 || v.spell_particles != 0 || v.pbr_shading != 0 ||
           v.combat_particles != 0 || v.status_aura_fx != 0 || v.battle_modern_fx != 0 ||
           v.experimental_pbr_mode != 0 || v.experimental_shadow_mode != 0 ||
           v.experimental_spell_aura_mode != 0 || v.cas_sharpness != 0 || v.aa_mode != 0 ||
           v.dither_mode != 0 || v.color_24bit || v.chroma_smooth || v.linear_filter ||
           v.battle_occlusion_reveal != 0 || v.hdr_mode != 0 || v.tonemap_mode != 0;
}

TextureScaleSystem::TextureScaleSystem() noexcept
    : m_algo(static_cast<int>(platform::gfx::TextureScaleAlgo::Mmpx))
{
}

void RewindSystem::Disable()
{
    m_buffer.reset();
}

void RewindSystem::SetAllowAsyncCompress(bool allowed) noexcept
{
    m_allow_async = allowed;
    if (!m_allow_async)
    {
        m_config.async_compress = false;
        if (m_buffer)
        {
            m_buffer->SetAsyncCompress(false);
        }
    }
}

void RewindSystem::OnSettings(const Settings& settings)
{
    if constexpr (!core::kSaveStatesEnabled)
    {
        SetEnabled(false);
        return;
    }
    constexpr std::size_t kBytesPerMiB = 1024UZ * 1024UZ;
    const auto mb = std::clamp(settings.rewind_memory_mb, kMinRewindMemoryMb, kMaxRewindMemoryMb);
    const std::size_t max_mb = std::numeric_limits<std::size_t>::max() / kBytesPerMiB;
    const std::size_t clamped_mb = std::min(static_cast<std::size_t>(mb), max_mb);
    m_config.max_memory_bytes = clamped_mb * kBytesPerMiB;
    m_config.async_compress = m_allow_async && settings.async_rewind;
    SetEnabled(settings.rewind_enabled);
    if (m_buffer)
    {
        m_buffer->SetMemoryBudget(m_config.max_memory_bytes);
        m_buffer->SetAsyncCompress(m_config.async_compress);
    }
}

std::size_t RewindSystem::HeapBytes() const noexcept
{
    if (!m_buffer)
    {
        return 0U;
    }
    return sizeof(RewindBuffer) + m_buffer->AllocatedBytes();
}

void CrashRecorderSystem::Enable()
{
    if (!m_reporter)
    {
        m_reporter = std::make_unique<CrashReporter>();
        m_reporter->Start(m_config);
    }
}

void CrashRecorderSystem::Disable()
{
    if (m_reporter)
    {
        m_reporter->Stop();
        m_reporter.reset();
    }
}

std::size_t CrashRecorderSystem::HeapBytes() const noexcept
{
    return m_reporter ? sizeof(CrashReporter) : 0U;
}

void HudController::Enable()
{
    if (!m_metrics)
    {
        m_metrics = std::make_unique<MetricsTracker>();
    }
}

void HudController::Disable()
{
    m_metrics.reset();
}

void HudController::OnSettings(const Settings& settings)
{
    SetEnabled(settings.metrics_hud_mode > 0);
}

std::size_t HudController::HeapBytes() const noexcept
{
    return m_metrics ? sizeof(MetricsTracker) : 0U;
}

void InputDisplayController::OnSettings(const Settings& settings)
{
    SetEnabled(settings.input_display);
}

void WidescreenController::Disable()
{
    m_aspect_mode = kDefaultAspectMode;
    m_widescreen_mode = 0;
    if (m_apply_preset != nullptr)
    {
        m_apply_preset(kDefaultAspectMode, 0);
    }
}

void WidescreenController::OnSettings(const Settings& settings)
{
    m_aspect_mode = settings.aspect_mode;
    m_widescreen_mode = settings.widescreen_mode;
    if (m_apply_preset != nullptr)
    {
        m_apply_preset(m_aspect_mode, m_widescreen_mode);
    }
}

namespace
{
VideoFilterState NeutralVideoFilterState() noexcept
{
    VideoFilterState state{};
    VideoSettings& v = state.video;
    v.tex_3d_filter = 0;
    v.pixel_art_smoothing = 0;
    v.texture_policy = 0;
    v.present_shader = VideoFiltersSystem::kDefaultOutputFilter;
    v.post_aa_mode = 0;
    v.display_effect = 0;
    v.battle_occlusion_reveal = 0;
    v.wide_boss_framing = false;
    v.hdr_mode = 0;
    v.tonemap_mode = 0;
    v.aa_mode = 0;
    v.dither_mode = 0;
    v.color_24bit = false;
    v.chroma_smooth = false;
    v.linear_filter = false;
    v.glow_colors = {-1, -1, -1, -1};
    return state;
}
} // namespace

void VideoFiltersSystem::Disable()
{
    m_state = NeutralVideoFilterState();
    if (m_apply != nullptr)
    {
        m_apply(m_state);
    }
}

void VideoFiltersSystem::OnSettings(const Settings& settings)
{
    m_state.video = static_cast<const VideoSettings&>(settings);
    const bool enhanced = DetectLookPreset(settings) != static_cast<int>(LookPreset::Vanilla);
    m_state.video.modern_shadows = settings.modern_shadows && enhanced;
    m_state.video.modern_lighting = settings.modern_lighting && enhanced;
    m_state.video.diorama_details = settings.diorama_details && enhanced;
    m_state.video.wide_boss_framing = settings.wide_boss_framing && enhanced;
    m_state.video.base_light = enhanced ? settings.base_light : 100;
    m_state.flash_reduction = settings.flash_reduction;
    m_state.impact_motion = m_state.video.diorama_details && !settings.reduced_motion &&
                            !settings.flash_reduction && settings.screen_shake > 0;
    if (m_apply != nullptr)
    {
        m_apply(m_state);
    }
}

int TextureScaleSystem::NormalizeScale(int scale) noexcept
{
    constexpr int kScale2x = 2;
    constexpr int kScale4x = 4;
    constexpr int kScale8x = 8;
    constexpr int kScale16x = 16;
    if (scale <= 1)
    {
        return 0;
    }
    if (scale >= kScale16x)
    {
        return kScale16x;
    }
    if (scale >= kScale8x)
    {
        return kScale8x;
    }
    return scale >= kScale4x ? kScale4x : kScale2x;
}

void TextureScaleSystem::Disable()
{
    m_scale = 0;
    m_algo = static_cast<int>(platform::gfx::TextureScaleAlgo::Mmpx);
    if (m_apply != nullptr)
    {
        m_apply(0, m_algo);
    }
}

void TextureScaleSystem::OnSettings(const Settings& settings)
{
    m_scale = NormalizeScale(settings.texture_scale);
    m_algo = static_cast<int>(platform::gfx::TextureScaleAlgo::Mmpx);
    if (m_apply != nullptr)
    {
        m_apply(m_scale, m_algo);
    }
}

void AudioFiltersSystem::Disable()
{
    m_low_pass = false;
    m_character = 0;
    m_device.clear();
    if (m_apply != nullptr)
    {
        m_apply(m_apply_user, false, 0, m_device);
    }
}

void AudioFiltersSystem::OnSettings(const Settings& settings)
{
    m_low_pass = settings.audio_low_pass;
    m_character = settings.audio_character;
    m_device = settings.audio_device;
    if (m_apply != nullptr)
    {
        m_apply(m_apply_user, m_low_pass, m_character, m_device);
    }
}

std::size_t SnapshotFileWriter::HeapBytes() const noexcept
{
    if (!m_scratch)
    {
        return 0U;
    }
    return sizeof(std::vector<std::uint8_t>) + m_scratch->capacity();
}

std::vector<std::uint8_t>& SnapshotFileWriter::ScratchBuffer()
{
    if (!m_scratch)
    {
        m_scratch = std::make_unique<std::vector<std::uint8_t>>();
    }
    return *m_scratch;
}

void SnapshotFileWriter::DiscardScratch() noexcept
{
    if (m_scratch)
    {
        std::vector<std::uint8_t>().swap(*m_scratch);
        m_scratch.reset();
    }
}

bool SnapshotFileWriter::Commit(const std::filesystem::path& path, DiskWorker* worker,
                                std::span<const std::uint8_t> bytes)
{
    auto& buf = ScratchBuffer();
    buf.assign(bytes.begin(), bytes.end());
    return CommitScratch(path, worker);
}

bool SnapshotFileWriter::CommitScratch(const std::filesystem::path& path, DiskWorker* worker)
{
    if (!m_scratch || m_scratch->empty() || path.empty())
    {
        return false;
    }
    const bool ok = WriteSnapshotBytes(path, std::move(*m_scratch), worker);
    DiscardScratch();
    return ok;
}

void CrashBackupSystem::Configure(std::filesystem::path dir)
{
    m_dir = std::move(dir);
    m_backup_path = m_dir.empty() ? std::filesystem::path{} : (m_dir / "crash_backup.b3s");
    m_marker_path = m_dir.empty() ? std::filesystem::path{} : (m_dir / kMarkerFile);
    m_failed_path = m_dir.empty() ? std::filesystem::path{} : (m_dir / "crash_backup.failed.b3s");
}

void CrashBackupSystem::Disable()
{
    FlagFeature::Disable();
    m_pending_prompt = false;
    m_writer.DiscardScratch();
}

void CrashBackupSystem::OnSettings(const Settings& settings)
{
    if constexpr (!core::kSaveStatesEnabled)
    {
        SetEnabled(false);
        return;
    }
    m_interval_minutes = std::max(0, settings.crash_backup_minutes);
    SetEnabled(m_interval_minutes > 0);
    if (IsEnabled() && m_eligible_session && !m_owns_session && !m_recovery_open)
    {
        ClaimMarker();
    }
    else if (!IsEnabled())
    {
        EndSession();
    }
}

std::size_t CrashBackupSystem::HeapBytes() const noexcept
{
    return m_writer.HeapBytes();
}

void CrashBackupSystem::BeginSession(bool windowed, bool vanilla)
{
    m_pending_prompt = false;
    m_owns_session = false;
    m_recovery_open = false;
    m_eligible_session = windowed && !vanilla && !m_marker_path.empty();
    if (!m_eligible_session || !IsEnabled())
    {
        return;
    }
    std::error_code marker_ec;
    std::error_code backup_ec;
    const auto marker_time = std::filesystem::last_write_time(m_marker_path, marker_ec);
    const auto backup_time = std::filesystem::last_write_time(m_backup_path, backup_ec);
    m_pending_prompt = !marker_ec && !backup_ec && backup_time >= marker_time;
    m_recovery_open = m_pending_prompt;
    if (!m_pending_prompt)
    {
        ClaimMarker();
    }
}

void CrashBackupSystem::ResolvePendingRecovery()
{
    m_recovery_open = false;
    if (m_eligible_session && IsEnabled() && !m_owns_session)
    {
        ClaimMarker();
    }
}

void CrashBackupSystem::ClaimMarker()
{
    constexpr std::uint8_t kMarkerByte = 1U;
    const std::span<const std::uint8_t> marker(&kMarkerByte, 1U);
    m_owns_session = core::fs::WriteFileAtomic(m_marker_path, marker);
}

void CrashBackupSystem::EndSession()
{
    if (!m_owns_session)
    {
        return;
    }
    m_owns_session = false;
    std::error_code ec;
    std::filesystem::remove(m_marker_path, ec);
}

std::filesystem::path CrashBackupSystem::SetAsideFailedBackup()
{
    std::error_code ec;
    std::string error;
    if (m_failed_path.empty() || std::filesystem::exists(m_failed_path, ec) || ec ||
        !core::os::ReplaceFileAtomicPlatform(m_backup_path, m_failed_path, &error))
    {
        m_captures_blocked = true;
        return {};
    }
    return m_failed_path;
}

bool CrashBackupSystem::ShouldCapture(std::uint64_t vsync, std::size_t image_count) noexcept
{
    if (!m_owns_session || m_captures_blocked || !IsEnabled() || m_interval_minutes <= 0 ||
        m_backup_path.empty())
    {
        return false;
    }
    m_last_capture_vsync = std::min(m_last_capture_vsync, vsync);
    if (m_pending_image_capture && vsync + kImageLoadSettleVBlanks < m_pending_image_vsync)
    {
        m_pending_image_vsync = vsync + kImageLoadSettleVBlanks;
    }
    if (image_count != m_seen_image_count)
    {
        m_seen_image_count = image_count;
        m_pending_image_capture = true;
        m_pending_image_vsync = vsync + kImageLoadSettleVBlanks;
    }
    if (m_pending_image_capture)
    {
        return vsync >= m_pending_image_vsync;
    }
    if (!m_has_captured)
    {
        return vsync >= kImageLoadSettleVBlanks;
    }
    const std::uint64_t interval_vblanks =
        static_cast<std::uint64_t>(m_interval_minutes) * kVBlanksPerMinute;
    return vsync >= m_last_capture_vsync + interval_vblanks;
}

bool CrashBackupSystem::CommitCapture(DiskWorker* worker, std::uint64_t vsync,
                                      std::size_t image_count)
{
    if (!IsEnabled() || !m_writer.CommitScratch(m_backup_path, worker))
    {
        return false;
    }
    RecordCapture(vsync, image_count);
    return true;
}

void CrashBackupSystem::RecordCapture(std::uint64_t vsync, std::size_t image_count) noexcept
{
    m_has_captured = true;
    m_pending_image_capture = false;
    m_last_capture_vsync = vsync;
    m_seen_image_count = image_count;
}

void FastStoryController::Disable()
{
    const bool was_enabled = IsEnabled();
    FlagFeature::Disable();
    if (was_enabled && m_apply != nullptr)
    {
        m_apply(1);
    }
}

void FastStoryController::OnVBlank(const FeatureVBlankContext& ctx)
{
    if (!IsEnabled() || !ctx.before_step || m_apply == nullptr)
    {
        return;
    }
    m_apply(m_message_speed);
}

void FastStoryController::OnSettings(const Settings& settings)
{
    m_message_speed = settings.message_speed;
    // Keep the VBlank hook active at 1x for live play so confirm presses still finish the
    // current reveal page without dropping the input, while preserving retail cadence in
    // scripted --input replays.
    SetEnabled(m_allow_reveal_skip || m_message_speed != 1);
}

void BattleFastForwardController::ConfigurePrefixes(std::string_view battle_prefix,
                                                    std::string_view boss_prefix) noexcept
{
    m_battle_prefix = battle_prefix;
    m_boss_prefix = boss_prefix;
}

void BattleFastForwardController::Disable()
{
    FlagFeature::Disable();
    m_in_battle = false;
    m_paused_for_battle = false;
}

void BattleFastForwardController::OnSettings(const Settings& settings)
{
    m_speed = settings.fast_forward_speed;
    SetEnabled(settings.battle_fast_forward);
}

void BattleFastForwardController::OnImagesChanged(const runtime::OverlayRegistry& registry)
{
    if (!IsEnabled())
    {
        m_in_battle = false;
        m_paused_for_battle = false;
        return;
    }
    bool found = false;
    for (const runtime::ProgramImage* img : registry.Installed())
    {
        if (img == nullptr || img->name == nullptr)
        {
            continue;
        }
        const std::string_view name(img->name);
        if ((!m_battle_prefix.empty() && name.starts_with(m_battle_prefix)) ||
            (!m_boss_prefix.empty() && name.starts_with(m_boss_prefix)))
        {
            found = true;
            break;
        }
    }
    if (!found)
    {
        m_paused_for_battle = false;
    }
    m_in_battle = found;
}

unsigned BattleFastForwardController::ActiveSteps() const noexcept
{
    if (!IsBattleActive())
    {
        return 0U;
    }
    if (m_speed == kUncappedFastForwardSpeed)
    {
        return kMaxFastForwardPreset;
    }
    return core::math::Clamp(m_speed, kMinFastForwardSpeed, kMaxFastForwardSpeed);
}

bool BattleFastForwardController::IsUncapped() const noexcept
{
    return IsBattleActive() && m_speed == kUncappedFastForwardSpeed;
}

void LogoSkipController::BindMachine(runtime::Machine* machine) noexcept
{
    m_machine = machine;
    if (m_machine != nullptr)
    {
        m_machine->SetSkipLogo(IsEnabled());
    }
}

void LogoSkipController::Enable()
{
    FlagFeature::Enable();
    if (m_machine != nullptr)
    {
        m_machine->SetSkipLogo(true);
    }
}

void LogoSkipController::Disable()
{
    FlagFeature::Disable();
    if (m_machine != nullptr)
    {
        m_machine->SetSkipLogo(false);
    }
}

void LogoSkipController::OnSettings(const Settings& settings)
{
    SetEnabled(settings.skip_logo);
}

void AutoSaveAreaSystem::Configure(const std::filesystem::path& data_dir,
                                   std::string_view area_prefix)
{
    m_save_path = AutoSaveStatePath(data_dir);
    m_area_prefix = area_prefix;
}

void AutoSaveAreaSystem::Disable()
{
    FlagFeature::Disable();
    m_pending_capture = false;
    m_active_area.clear();
    m_settle_target_vsync = 0U;
    m_writer.DiscardScratch();
}

void AutoSaveAreaSystem::OnSettings(const Settings& settings)
{
    if constexpr (!core::kSaveStatesEnabled)
    {
        SetEnabled(false);
        return;
    }
    SetEnabled(settings.auto_save_area);
}

std::size_t AutoSaveAreaSystem::HeapBytes() const noexcept
{
    return m_writer.HeapBytes();
}

void AutoSaveAreaSystem::OnImagesChanged(const runtime::OverlayRegistry& registry)
{
    if (!IsEnabled() || m_area_prefix.empty())
    {
        return;
    }
    std::string_view area;
    for (const runtime::ProgramImage* img : registry.Installed())
    {
        if (img != nullptr && img->name != nullptr &&
            std::string_view(img->name).starts_with(m_area_prefix))
        {
            area = img->name;
            break;
        }
    }
    if (!area.empty() && area != m_active_area)
    {
        m_active_area = std::string(area);
        m_pending_capture = true;
        m_settle_target_vsync = 0U;
    }
}

bool AutoSaveAreaSystem::ShouldCapture(std::uint64_t vsync) noexcept
{
    if (!IsEnabled() || !m_pending_capture || m_save_path.empty())
    {
        return false;
    }
    if (m_settle_target_vsync == 0U || vsync + kAreaSettleVBlanks < m_settle_target_vsync)
    {
        m_settle_target_vsync = vsync + kAreaSettleVBlanks;
    }
    return vsync >= m_settle_target_vsync;
}

namespace
{
std::uint64_t FeedbackNowMs() noexcept
{
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}
} // namespace

void FeedbackSystem::Bind(IFeedbackSink* sink, SetEnabledFn set_enabled, PollFn poll, ResetFn reset,
                          IsFocusedFn is_focused) noexcept
{
    m_mixer.SetSink(sink);
    m_set_enabled = set_enabled;
    m_poll = poll;
    m_reset = reset;
    m_is_focused = is_focused;
    SyncEnabledMask();
}

void FeedbackSystem::SetAllowed(bool allowed) noexcept
{
    m_allowed = allowed;
    if (!allowed)
    {
        StopAll();
    }
    SyncEnabledMask();
}

void FeedbackSystem::Enable()
{
    m_enabled = true;
    SyncEnabledMask();
}

void FeedbackSystem::Disable()
{
    m_enabled = false;
    m_combat_particles = 0;
    m_spell_particles = 0;
    m_spell_impact_fx = 0;
    m_battle_modern_fx = 0;
    m_experimental_spell_aura_mode = 0;
    StopAll();
    SyncEnabledMask();
}

void FeedbackSystem::OnSettings(const Settings& settings)
{
    m_mixer.Configure(FeedbackSettings{
        .master_strength = settings.vibration_strength,
        .screen_shake = settings.reduced_motion ? 0 : settings.screen_shake,
        .combat = settings.vibration_combat,
        .field = settings.vibration_field,
        .menu_ui = settings.vibration_ui,
        .audio_ducking = settings.feedback_audio_ducking,
    });
    const bool calm = settings.reduced_motion || settings.flash_reduction;
    m_spell_impact_fx = calm ? 0 : settings.spell_impact_fx;
    m_spell_particles = calm ? 0 : settings.spell_particles;
    SetVisualEffectsLevels(settings.reduced_motion ? 0 : settings.combat_particles,
                           calm ? 0 : settings.battle_modern_fx,
                           calm ? 0 : settings.experimental_spell_aura_mode);
}

namespace
{
constexpr std::size_t kMaxFeedbackEventsPerVBlank = 64U;
constexpr std::size_t kSevereCoalescedHits = 3U;
constexpr float kCoalesceBoostPerHit = 0.12F;

std::uint8_t MergeFeedbackStyle(std::uint8_t existing, std::uint8_t incoming) noexcept
{
    const auto existing_flavor =
        static_cast<std::uint8_t>(existing & runtime::kFeedbackStyleFlavorMask);
    const auto incoming_flavor =
        static_cast<std::uint8_t>(incoming & runtime::kFeedbackStyleFlavorMask);
    const std::uint8_t flavor = existing_flavor != 0U ? existing_flavor : incoming_flavor;
    const auto flags = static_cast<std::uint8_t>(
        (existing | incoming) & (runtime::kFeedbackFlagBoss | runtime::kFeedbackFlagSevere));
    return static_cast<std::uint8_t>(flavor | flags);
}

struct CoalescedHit
{
    std::size_t slot = kMaxFeedbackEventsPerVBlank;
    std::size_t count = 0U;
    bool crit = false;
    float max_intensity = 0.0F;
    std::uint8_t style = 0U;

    void Record(const runtime::FeedbackEvent& event, bool is_crit,
                std::array<runtime::FeedbackEvent, kMaxFeedbackEventsPerVBlank>& events,
                std::size_t& event_count) noexcept
    {
        if (slot == kMaxFeedbackEventsPerVBlank)
        {
            slot = event_count++;
            events[slot] = event;
        }
        ++count;
        crit = crit || is_crit;
        max_intensity = std::max(max_intensity, std::clamp(event.intensity, 0.0F, 1.0F));
        style = MergeFeedbackStyle(style, event.style);
    }

    void Apply(std::array<runtime::FeedbackEvent, kMaxFeedbackEventsPerVBlank>& events,
               runtime::FeedbackCueID hit_cue, runtime::FeedbackCueID crit_cue) const noexcept
    {
        if (slot == kMaxFeedbackEventsPerVBlank)
        {
            return;
        }
        events[slot].cue = crit ? crit_cue : hit_cue;
        events[slot].intensity =
            std::min(1.0F, max_intensity + (kCoalesceBoostPerHit * static_cast<float>(count - 1U)));
        events[slot].style = count >= kSevereCoalescedHits
                                 ? static_cast<std::uint8_t>(style | runtime::kFeedbackFlagSevere)
                                 : style;
    }
};

std::size_t PollAndCoalesceFeedback(
    FeedbackSystem::PollFn poll,
    std::array<runtime::FeedbackEvent, kMaxFeedbackEventsPerVBlank>& events) noexcept
{
    std::size_t count = 0U;
    CoalescedHit outgoing{};
    CoalescedHit incoming{};
    runtime::FeedbackEvent event{};
    while (count < kMaxFeedbackEventsPerVBlank && poll(event))
    {
        if (event.cue == runtime::FeedbackCueID::OutgoingHit ||
            event.cue == runtime::FeedbackCueID::OutgoingCrit)
        {
            outgoing.Record(event, event.cue == runtime::FeedbackCueID::OutgoingCrit, events,
                            count);
        }
        else if (event.cue == runtime::FeedbackCueID::IncomingHit ||
                 event.cue == runtime::FeedbackCueID::IncomingCrit)
        {
            incoming.Record(event, event.cue == runtime::FeedbackCueID::IncomingCrit, events,
                            count);
        }
        else
        {
            events[count++] = event;
        }
    }
    outgoing.Apply(events, runtime::FeedbackCueID::OutgoingHit,
                   runtime::FeedbackCueID::OutgoingCrit);
    incoming.Apply(events, runtime::FeedbackCueID::IncomingHit,
                   runtime::FeedbackCueID::IncomingCrit);
    return count;
}
} // namespace

bool FeedbackSystem::HasPendingOutput() const noexcept
{
#if defined(ENGINE_TEXTURE_PACK)
    if (m_spells.Active())
    {
        return true;
    }
#endif
    return m_mixer.IsActive();
}

void FeedbackSystem::Dispatch(const FeedbackEvent& event, std::uint64_t now_ms)
{
#if defined(ENGINE_HAS_SDL)
    const auto cue = event.cue;
    const bool status = cue == FeedbackCueID::StatusInflict || cue == FeedbackCueID::StatusRecover;
    const bool spell = cue == FeedbackCueID::SpellCast || cue == FeedbackCueID::SpellImpact ||
                       (event.spell_id != 0U &&
                        (cue == FeedbackCueID::Heal || cue == FeedbackCueID::Revive || status));
  #if defined(ENGINE_TEXTURE_PACK)
    if (spell && m_spells.Trigger(event))
    {
        return;
    }
  #endif
    const bool crit = cue == FeedbackCueID::IncomingCrit || cue == FeedbackCueID::OutgoingCrit;
    if (m_spell_impact_fx > 0 && (crit || (spell && cue != FeedbackCueID::SpellCast && !status)))
    {
        DispatchSpellImpactRing(event, m_spell_impact_fx);
    }
    const int particles = spell ? m_spell_particles : m_combat_particles;
    DispatchVisualFeedbackEvent(event, particles, m_battle_modern_fx,
                                m_experimental_spell_aura_mode);
#endif
    if (m_allowed)
    {
        (void)m_mixer.Trigger(event, now_ms);
    }
}

void FeedbackSystem::OnVBlank(const FeatureVBlankContext& ctx)
{
    if (ctx.before_step)
    {
        return;
    }
    if (!m_enabled || (m_is_focused != nullptr && !m_is_focused()))
    {
        if (HasPendingOutput())
        {
            StopAll();
        }
        return;
    }
    const std::uint64_t now_ms = FeedbackNowMs();
#if defined(ENGINE_TEXTURE_PACK)
    m_spells.Begin(ctx.vsync, platform::gfx::CurrentSpellSource());
#endif
    if (m_poll)
    {
        std::array<FeedbackEvent, kMaxFeedbackEventsPerVBlank> events{};
        const std::size_t count = PollAndCoalesceFeedback(m_poll, events);
        for (std::size_t i = 0U; i < count; ++i)
        {
            Dispatch(events[i], now_ms);
        }
    }
#if defined(ENGINE_TEXTURE_PACK)
    if (m_spells.Active())
    {
        m_spells.Step({.mixer = m_allowed ? &m_mixer : nullptr,
                       .now_ms = now_ms,
                       .lights = m_battle_modern_fx > 0,
                       .particles = m_spell_particles > 0,
                       .hitstop = m_spell_impact_fx > 0});
    }
#endif
    m_mixer.Step(now_ms);
}

void FeedbackSystem::StepPaused(std::uint64_t now_ms) noexcept
{
    if (m_is_focused != nullptr && !m_is_focused())
    {
        if (HasPendingOutput())
        {
            StopAll();
        }
        return;
    }
    m_mixer.Step(now_ms);
}

bool FeedbackSystem::Preview(std::uint64_t now_ms) noexcept
{
    if (!m_enabled || !m_allowed)
    {
        return false;
    }
    return m_mixer.Preview(now_ms);
}

bool FeedbackSystem::TriggerEvent(const runtime::FeedbackEvent& event) noexcept
{
    if (!m_enabled || !m_allowed || (m_is_focused != nullptr && !m_is_focused()))
    {
        return false;
    }
    return m_mixer.Trigger(event, FeedbackNowMs());
}

bool FeedbackSystem::TriggerModRumble(std::uint16_t low, std::uint16_t high, std::uint32_t ms,
                                      std::uint64_t now_ms) noexcept
{
    if (!m_enabled || !m_allowed || (m_is_focused != nullptr && !m_is_focused()))
    {
        return false;
    }
    constexpr float kMaxU16 = 65535.0F;
    return m_mixer.TriggerCustom(static_cast<float>(low) / kMaxU16,
                                 static_cast<float>(high) / kMaxU16, ms, kModRumblePriority,
                                 now_ms);
}

void FeedbackSystem::StopAll() noexcept
{
#if defined(ENGINE_TEXTURE_PACK)
    m_spells.Reset();
#endif
    m_mixer.StopAll();
    if (m_reset != nullptr)
    {
        m_reset();
    }
}

void FeedbackSystem::SetVisualEffectsLevels(int combat_particles, int battle_modern_fx,
                                            int experimental_spell_aura_mode) noexcept
{
    m_combat_particles = combat_particles;
    m_battle_modern_fx = battle_modern_fx;
    m_experimental_spell_aura_mode = experimental_spell_aura_mode;
    SyncEnabledMask();
}

void FeedbackSystem::SyncEnabledMask() noexcept
{
    if (m_set_enabled != nullptr)
    {
        const std::uint32_t visual_mask =
            (m_combat_particles > 0 || m_spell_particles > 0 || m_spell_impact_fx > 0 ||
             m_battle_modern_fx > 0 || m_experimental_spell_aura_mode >= 2)
                ? (runtime::kFeedbackMaskCombat | runtime::kFeedbackMaskField |
                   runtime::kFeedbackMaskMinigame | runtime::kFeedbackMaskMenuUI)
                : 0U;
        // Scripted and headless replays need visual cues without haptics, shake or ducking.
        const auto mixer_mask = m_allowed ? m_mixer.ActiveCategoryMask() : 0U;
        m_set_enabled(m_enabled ? mixer_mask | visual_mask : 0U);
    }
}

}
