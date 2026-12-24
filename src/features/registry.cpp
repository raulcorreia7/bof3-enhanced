#include "features/registry.h"

#include "base/fs.h"
#include "base/log.h"
#include "base/math.h"
#include "base/os.h"
#include "engine/diagnostics/crash.h"
#include "engine/diagnostics/metrics.h"
#include "engine/feature_flags.h"
#include "engine/feedback/feedback.h"
#include "features/feature_registry.h"
#if defined(ENGINE_HAS_SDL)
  #include "engine/feedback/visual_feedback.h"
#endif
#include "engine/saves/saves.h"
#include "engine/settings/options.h"
#include "engine/worker.h"
#include "features/rewind/rewind.h"
#include "platform/video/video.h"
#include "platform/video/widescreen.h"
#include "runtime/feedback.h"
#include "runtime/images.h"
#include "runtime/machine.h"
#include "runtime/overlay_registry.h"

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

std::string PadColumn(std::string_view text, std::size_t width)
{
    std::string out(text);
    if (out.size() < width)
    {
        out.append(width - out.size(), ' ');
    }
    return out;
}

constexpr FeatureModuleEntry kCompiledFeatures[] = {
    {"hud", false},
    {"input_display", true},
    {"screenshot", false},
    {"crash_recorder", false},
    {"rewind", true},
    {"fast_forward", true},
    {"battle_fast_forward", true},
    {"crash_backup", true},
    {"auto_save_area", true},
    {"widescreen", true},
    {"video_filters", true},
    {"texture_scale", true},
    {"audio_filters", true},
    {"skip_logo", true},
    {"fast_cd_load", true},
    {"fast_story", true},
    {"cheats", true},
    {"feedback", true},
    {"", false},
};

constexpr std::size_t kCompiledFeatureCount =
    (sizeof(kCompiledFeatures) / sizeof(kCompiledFeatures[0])) - 1U;
}

bool CFeatureRegistry::Register(IFeature& feature)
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

void CFeatureRegistry::RebuildActiveOrdered()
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

void CFeatureRegistry::Track(IFeature& feature)
{
    if (std::ranges::find(m_cleanup, &feature) == m_cleanup.end())
    {
        m_cleanup.push_back(&feature);
        RebuildActiveOrdered();
    }
}

void CFeatureRegistry::Stop(IFeature& feature)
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

bool CFeatureRegistry::Start(IFeature& feature, bool vanilla)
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

bool CFeatureRegistry::EnableAll(bool vanilla)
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

void CFeatureRegistry::DisableAll()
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

void CFeatureRegistry::OnVBlankAll(const FeatureVBlankContext& ctx)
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

void CFeatureRegistry::OnSettingsAll(const Settings& settings, bool vanilla)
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

IFeature* CFeatureRegistry::Find(std::string_view name) const noexcept
{
    const auto position = std::ranges::lower_bound(m_features, name, {}, &IFeature::Name);
    return position != m_features.end() && (*position)->Name() == name ? *position : nullptr;
}

std::size_t CFeatureRegistry::EnabledCount() const noexcept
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

std::size_t CFeatureRegistry::TotalHeapBytes() const noexcept
{
    std::size_t total = 0U;
    for (const IFeature* feature : m_features)
    {
        total += feature->HeapBytes();
    }
    return total;
}

void CRewindFeature::Enable()
{
    if (!m_buffer)
    {
        m_buffer = std::make_unique<core::RewindBuffer>(m_config);
    }
}

void CRewindFeature::Disable()
{
    m_buffer.reset();
}

void CRewindFeature::SetAllowAsyncCompress(bool allowed) noexcept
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

void CRewindFeature::OnSettings(const Settings& settings)
{
    if constexpr (!runtime::kSaveStatesEnabled)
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

std::size_t CRewindFeature::HeapBytes() const noexcept
{
    if (!m_buffer)
    {
        return 0U;
    }
    return sizeof(core::RewindBuffer) + m_buffer->MemoryBytes();
}

void CCrashRecorderFeature::Enable()
{
    if (!m_reporter)
    {
        m_reporter = std::make_unique<CCrashReporter>();
        m_reporter->Start(m_config);
    }
}

void CCrashRecorderFeature::Disable()
{
    if (m_reporter)
    {
        m_reporter->Stop();
        m_reporter.reset();
    }
}

std::size_t CCrashRecorderFeature::HeapBytes() const noexcept
{
    return m_reporter ? sizeof(CCrashReporter) : 0U;
}

void CHudFeature::Enable()
{
    if (!m_metrics)
    {
        m_metrics = std::make_unique<MetricsTracker>();
    }
}

void CHudFeature::Disable()
{
    m_metrics.reset();
}

void CHudFeature::OnSettings(const Settings& settings)
{
    SetEnabled(settings.metrics_hud_mode > 0);
}

std::size_t CHudFeature::HeapBytes() const noexcept
{
    return m_metrics ? sizeof(MetricsTracker) : 0U;
}

void CInputDisplayFeature::OnSettings(const Settings& settings)
{
    SetEnabled(settings.input_display);
}

int CWidescreenFeature::ExtraColsForMode(int mode) noexcept
{
    return platform::ResolveWidescreenPresetExtraCols(mode);
}

void CWidescreenFeature::Disable()
{
    m_aspect_mode = kDefaultAspectMode;
    m_widescreen_mode = 0;
    if (m_apply != nullptr)
    {
        m_apply(kDefaultAspectMode, 0);
    }
}

void CWidescreenFeature::OnSettings(const Settings& settings)
{
    m_aspect_mode = settings.aspect_mode;
    m_widescreen_mode = settings.widescreen_mode;
    if (m_apply != nullptr)
    {
        m_apply(m_aspect_mode, ExtraCols());
    }
}

void CVideoFiltersFeature::Disable()
{
    m_state = VideoFilterState{};
    if (m_apply != nullptr)
    {
        m_apply(m_state);
    }
}

namespace
{
void ApplyFilterCoreSettings(VideoFilterState& state, const Settings& settings) noexcept
{
    state.texture_filter = settings.tex_3d_filter;
    state.pixel_art_smoothing = settings.pixel_art_smoothing;
    state.texture_policy = settings.texture_policy;
    state.output_filter = settings.present_shader;
    state.post_aa_mode = settings.post_aa_mode;
    state.display_effect = settings.display_effect;
    state.radiance_cascades = settings.radiance_cascades;
    state.radiance_all_lighting = settings.radiance_all_lighting;
    state.soft_shadows = settings.soft_shadows;
    state.light_intensity = settings.light_intensity;
    state.light_reach = settings.light_reach;
    state.shadow_strength = settings.shadow_strength;
    state.ambient_occlusion = settings.ambient_occlusion;
    state.rim_lighting = settings.rim_lighting;
    state.light_shafts = settings.light_shafts;
    state.ambient_particles = settings.ambient_particles;
    state.environment_light = settings.environment_light;
    state.water_effects = settings.water_effects;
    state.footstep_particles = settings.footstep_particles;
    state.day_night_cycle = settings.day_night_cycle;
    state.weather = settings.weather;
    state.color_grade = settings.color_grade;
    state.mist = settings.mist;
}

void ApplyFilterPolishSettings(VideoFilterState& state, const Settings& settings) noexcept
{
    state.depth_fog = settings.depth_fog;
    state.scene_detail = settings.scene_detail;
    state.surface_sheen = settings.surface_sheen;
    state.bloom = settings.bloom;
    state.contact_shadows = settings.contact_shadows;
    state.pbr_micro_relief = settings.pbr_micro_relief;
    state.dynamic_caustics = settings.dynamic_caustics;
    state.spell_impact_fx = settings.spell_impact_fx;
    state.cinematic_vignette = settings.cinematic_vignette;
    state.sprite_lighting = settings.sprite_lighting;
    state.spell_particles = settings.spell_particles;
    state.spell_geometry_polish = settings.spell_geometry_polish;
    state.gi_bounce = settings.gi_bounce;
    state.character_micro_fx = settings.character_micro_fx;
    state.transition_polish = settings.transition_polish;
    state.reactive_world_light = settings.reactive_world_light;
    state.depth_of_field = settings.depth_of_field;
    state.cas_sharpness = settings.cas_sharpness;
    state.aa_mode = settings.aa_mode;
    state.dither_mode = settings.dither_mode;
    state.color_24bit = settings.color_24bit;
    state.chroma_smooth = settings.chroma_smooth;
    state.linear_filter = settings.linear_filter;
}

void ApplyFilterModernSettings(VideoFilterState& state, const Settings& settings) noexcept
{
    state.pbr_shading = settings.pbr_shading;
    state.shadow_maps = settings.shadow_maps;
    state.combat_particles = settings.combat_particles;
    state.status_aura_fx = settings.status_aura_fx;
    state.battle_modern_fx = settings.battle_modern_fx;
    state.experimental_pbr_mode = settings.experimental_pbr_mode;
    state.experimental_shadow_mode = settings.experimental_shadow_mode;
    state.experimental_spell_aura_mode = settings.experimental_spell_aura_mode;
    state.yoshikawa_style = settings.yoshikawa_style;
}
} // namespace

void CVideoFiltersFeature::OnSettings(const Settings& settings)
{
    m_state = VideoFilterState{};
    ApplyFilterCoreSettings(m_state, settings);
    ApplyFilterPolishSettings(m_state, settings);
    ApplyFilterModernSettings(m_state, settings);
    if (m_apply != nullptr)
    {
        m_apply(m_state);
    }
}

int CTextureScaleFeature::NormalizeScale(int scale) noexcept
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

void CTextureScaleFeature::Disable()
{
    m_scale = 0;
    m_algo = static_cast<int>(platform::TextureScaleAlgo::Mmpx);
    if (m_apply != nullptr)
    {
        m_apply(0, m_algo);
    }
}

void CTextureScaleFeature::OnSettings(const Settings& settings)
{
    m_scale = NormalizeScale(settings.texture_scale);
    m_algo = static_cast<int>(platform::TextureScaleAlgo::Mmpx);
    if (m_apply != nullptr)
    {
        m_apply(m_scale, m_algo);
    }
}

void CAudioFiltersFeature::Disable()
{
    m_low_pass = false;
    m_character = 0;
    m_device.clear();
    if (m_apply != nullptr)
    {
        m_apply(m_apply_user, false, 0, m_device);
    }
}

void CAudioFiltersFeature::OnSettings(const Settings& settings)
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

void CCrashBackupFeature::Configure(std::filesystem::path dir)
{
    m_dir = std::move(dir);
    m_backup_path = m_dir.empty() ? std::filesystem::path{} : (m_dir / "crash_backup.b3s");
    m_marker_path = m_dir.empty() ? std::filesystem::path{} : (m_dir / kMarkerFile);
    m_failed_path = m_dir.empty() ? std::filesystem::path{} : (m_dir / "crash_backup.failed.b3s");
}

void CCrashBackupFeature::Disable()
{
    CFlagFeature::Disable();
    m_pending_prompt = false;
    m_writer.DiscardScratch();
}

void CCrashBackupFeature::OnSettings(const Settings& settings)
{
    if constexpr (!runtime::kSaveStatesEnabled)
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

std::size_t CCrashBackupFeature::HeapBytes() const noexcept
{
    return m_writer.HeapBytes();
}

void CCrashBackupFeature::BeginSession(bool windowed, bool vanilla)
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

void CCrashBackupFeature::ResolvePendingRecovery()
{
    m_recovery_open = false;
    if (m_eligible_session && IsEnabled() && !m_owns_session)
    {
        ClaimMarker();
    }
}

void CCrashBackupFeature::ClaimMarker()
{
    constexpr std::uint8_t kMarkerByte = 1U;
    const std::span<const std::uint8_t> marker(&kMarkerByte, 1U);
    m_owns_session = core::WriteFileAtomic(m_marker_path, marker);
}

void CCrashBackupFeature::EndSession()
{
    if (!m_owns_session)
    {
        return;
    }
    m_owns_session = false;
    std::error_code ec;
    std::filesystem::remove(m_marker_path, ec);
}

std::filesystem::path CCrashBackupFeature::SetAsideFailedBackup()
{
    std::error_code ec;
    std::string error;
    if (m_failed_path.empty() || std::filesystem::exists(m_failed_path, ec) || ec ||
        !core::ReplaceFileAtomicPlatform(m_backup_path, m_failed_path, &error))
    {
        m_captures_blocked = true;
        return {};
    }
    return m_failed_path;
}

bool CCrashBackupFeature::ShouldCapture(std::uint64_t vsync, std::size_t image_count) noexcept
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

bool CCrashBackupFeature::CommitCapture(DiskWorker* worker, std::uint64_t vsync,
                                        std::size_t image_count)
{
    if (!IsEnabled() || !m_writer.CommitScratch(m_backup_path, worker))
    {
        return false;
    }
    RecordCapture(vsync, image_count);
    return true;
}

void CCrashBackupFeature::RecordCapture(std::uint64_t vsync, std::size_t image_count) noexcept
{
    m_has_captured = true;
    m_pending_image_capture = false;
    m_last_capture_vsync = vsync;
    m_seen_image_count = image_count;
}

void CFastStoryFeature::Disable()
{
    const bool was_enabled = IsEnabled();
    CFlagFeature::Disable();
    if (was_enabled && m_apply != nullptr)
    {
        m_apply(1);
    }
}

void CFastStoryFeature::OnVBlank(const FeatureVBlankContext& ctx)
{
    if (!IsEnabled() || !ctx.before_step || m_apply == nullptr)
    {
        return;
    }
    m_apply(m_message_speed);
}

void CFastStoryFeature::OnSettings(const Settings& settings)
{
    m_message_speed = settings.message_speed;
    // Keep the VBlank hook active at 1x for live play so confirm presses still finish the
    // current reveal page without dropping the input, while preserving retail cadence in
    // scripted --input replays.
    SetEnabled(m_allow_reveal_skip || m_message_speed != 1);
}

void CBattleFastForwardFeature::ConfigurePrefixes(std::string_view battle_prefix,
                                                  std::string_view boss_prefix) noexcept
{
    m_battle_prefix = battle_prefix;
    m_boss_prefix = boss_prefix;
}

void CBattleFastForwardFeature::Disable()
{
    CFlagFeature::Disable();
    m_in_battle = false;
}

void CBattleFastForwardFeature::OnSettings(const Settings& settings)
{
    m_speed = settings.fast_forward_speed;
    SetEnabled(settings.battle_fast_forward);
}

void CBattleFastForwardFeature::OnImagesChanged(const runtime::OverlayRegistry& registry)
{
    if (!IsEnabled())
    {
        m_in_battle = false;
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
    m_in_battle = found;
}

unsigned CBattleFastForwardFeature::ActiveSteps() const noexcept
{
    if (!IsBattleActive())
    {
        return 0U;
    }
    if (m_speed == kUncappedFastForwardSpeed)
    {
        return kMaxFastForwardPreset;
    }
    return core::Clamp(m_speed, kMinFastForwardSpeed, kMaxFastForwardSpeed);
}

bool CBattleFastForwardFeature::IsUncapped() const noexcept
{
    return IsBattleActive() && m_speed == kUncappedFastForwardSpeed;
}

void CLogoSkipFeature::BindMachine(runtime::Machine* machine) noexcept
{
    m_machine = machine;
    if (m_machine != nullptr)
    {
        m_machine->SetSkipLogo(IsEnabled());
    }
}

void CLogoSkipFeature::Enable()
{
    CFlagFeature::Enable();
    if (m_machine != nullptr)
    {
        m_machine->SetSkipLogo(true);
    }
}

void CLogoSkipFeature::Disable()
{
    CFlagFeature::Disable();
    if (m_machine != nullptr)
    {
        m_machine->SetSkipLogo(false);
    }
}

void CLogoSkipFeature::OnSettings(const Settings& settings)
{
    SetEnabled(settings.skip_logo);
}

void CAutoSaveAreaFeature::Configure(const std::filesystem::path& data_dir,
                                     std::string_view area_prefix)
{
    m_save_path = AutoSaveStatePath(data_dir);
    m_area_prefix = area_prefix;
}

void CAutoSaveAreaFeature::Disable()
{
    CFlagFeature::Disable();
    m_pending_capture = false;
    m_active_area.clear();
    m_settle_target_vsync = 0U;
    m_writer.DiscardScratch();
}

void CAutoSaveAreaFeature::OnSettings(const Settings& settings)
{
    if constexpr (!runtime::kSaveStatesEnabled)
    {
        SetEnabled(false);
        return;
    }
    SetEnabled(settings.auto_save_area);
}

std::size_t CAutoSaveAreaFeature::HeapBytes() const noexcept
{
    return m_writer.HeapBytes();
}

void CAutoSaveAreaFeature::OnImagesChanged(const runtime::OverlayRegistry& registry)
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

bool CAutoSaveAreaFeature::ShouldCapture(std::uint64_t vsync) noexcept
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

void CFeedbackFeature::Bind(IFeedbackSink* sink, SetEnabledFn set_enabled, PollFn poll,
                            ResetFn reset, IsFocusedFn is_focused) noexcept
{
    m_mixer.SetSink(sink);
    m_set_enabled = set_enabled;
    m_poll = poll;
    m_reset = reset;
    m_is_focused = is_focused;
    SyncEnabledMask();
}

void CFeedbackFeature::SetAllowed(bool allowed) noexcept
{
    m_allowed = allowed;
    if (!allowed)
    {
        StopAll();
    }
    SyncEnabledMask();
}

void CFeedbackFeature::Enable()
{
    m_enabled = true;
    SyncEnabledMask();
}

void CFeedbackFeature::Disable()
{
    m_enabled = false;
    m_combat_particles = 0;
    m_battle_modern_fx = 0;
    m_experimental_spell_aura_mode = 0;
    StopAll();
    SyncEnabledMask();
}

void CFeedbackFeature::OnSettings(const Settings& settings)
{
    m_mixer.Configure(FeedbackSettings{
        .master_strength = settings.vibration_strength,
        .screen_shake = settings.screen_shake,
        .combat = settings.vibration_combat,
        .field = settings.vibration_field,
        .menu_ui = settings.vibration_ui,
        .audio_ducking = settings.feedback_audio_ducking,
    });
    m_combat_particles = settings.combat_particles;
    m_battle_modern_fx = settings.battle_modern_fx;
    m_experimental_spell_aura_mode = settings.experimental_spell_aura_mode;
    SyncEnabledMask();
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
    CFeedbackFeature::PollFn poll,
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

void CFeedbackFeature::OnVBlank(const FeatureVBlankContext& ctx)
{
    if (ctx.before_step)
    {
        return;
    }
    if (!m_enabled || !m_allowed || (m_is_focused != nullptr && !m_is_focused()))
    {
        if (m_mixer.IsActive())
        {
            StopAll();
        }
        return;
    }
    const std::uint64_t now_ms = FeedbackNowMs();
    if (m_poll != nullptr)
    {
        std::array<runtime::FeedbackEvent, kMaxFeedbackEventsPerVBlank> events{};
        const std::size_t count = PollAndCoalesceFeedback(m_poll, events);
        for (std::size_t i = 0U; i < count; ++i)
        {
#if defined(ENGINE_HAS_SDL)
            runtime::DispatchVisualFeedbackEvent(events[i], m_combat_particles, m_battle_modern_fx,
                                                 m_experimental_spell_aura_mode);
#endif
            (void)m_mixer.Trigger(events[i], now_ms);
        }
    }
    m_mixer.Step(now_ms);
}

void CFeedbackFeature::StepPaused(std::uint64_t now_ms) noexcept
{
    if (m_is_focused != nullptr && !m_is_focused())
    {
        if (m_mixer.IsActive())
        {
            StopAll();
        }
        return;
    }
    m_mixer.Step(now_ms);
}

bool CFeedbackFeature::Preview(std::uint64_t now_ms) noexcept
{
    if (!m_enabled || !m_allowed)
    {
        return false;
    }
    return m_mixer.Preview(now_ms);
}

bool CFeedbackFeature::TriggerEvent(const runtime::FeedbackEvent& event) noexcept
{
    if (!m_enabled || !m_allowed || (m_is_focused != nullptr && !m_is_focused()))
    {
        return false;
    }
    return m_mixer.Trigger(event, FeedbackNowMs());
}

bool CFeedbackFeature::TriggerModRumble(std::uint16_t low, std::uint16_t high, std::uint32_t ms,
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

void CFeedbackFeature::StopAll() noexcept
{
    m_mixer.StopAll();
    if (m_reset != nullptr)
    {
        m_reset();
    }
}

void CFeedbackFeature::SetVisualEffectsLevels(int combat_particles, int battle_modern_fx,
                                              int experimental_spell_aura_mode) noexcept
{
    m_combat_particles = combat_particles;
    m_battle_modern_fx = battle_modern_fx;
    m_experimental_spell_aura_mode = experimental_spell_aura_mode;
    SyncEnabledMask();
}

void CFeedbackFeature::SyncEnabledMask() noexcept
{
    if (m_set_enabled != nullptr)
    {
        const std::uint32_t visual_mask =
            (m_combat_particles > 0 || m_battle_modern_fx > 0)
                ? (runtime::kFeedbackMaskCombat | runtime::kFeedbackMaskField |
                   runtime::kFeedbackMaskMinigame | runtime::kFeedbackMaskMenuUI)
                : 0U;
        const std::uint32_t mask =
            (m_enabled && m_allowed) ? (m_mixer.ActiveCategoryMask() | visual_mask) : 0U;
        m_set_enabled(mask);
    }
}

std::span<const FeatureModuleEntry> CompiledFeatureCatalog() noexcept
{
    return {kCompiledFeatures, kCompiledFeatureCount};
}

std::string FormatFeaturesMarkdown()
{
    constexpr std::size_t kCols = 3U;
    constexpr std::array<std::string_view, kCols> kHeaders = {"feature", "default", "vanilla"};
    std::array<std::size_t, kCols> widths{};
    for (std::size_t c = 0U; c < kCols; ++c)
    {
        widths[c] = kHeaders[c].size();
    }
    const auto catalog = CompiledFeatureCatalog();
    std::vector<std::array<std::string, kCols>> rows;
    rows.reserve(catalog.size());
    for (const FeatureModuleEntry& entry : catalog)
    {
        std::array<std::string, kCols> row = {
            std::string(entry.name),
            std::string("Off"),
            std::string(entry.vanilla_off ? "Disabled" : "Diagnostic"),
        };
        for (std::size_t c = 0U; c < kCols; ++c)
        {
            widths[c] = std::max(widths[c], row[c].size());
        }
        rows.push_back(std::move(row));
    }
    auto format_line = [&](const auto& cols)
    {
        std::string line = "|";
        for (std::size_t c = 0U; c < kCols; ++c)
        {
            line += " " + PadColumn(cols[c], widths[c]) + " |";
        }
        line += '\n';
        return line;
    };
    std::string out = format_line(kHeaders);
    std::array<std::string, kCols> sep{};
    for (std::size_t c = 0U; c < kCols; ++c)
    {
        sep[c] = std::string(widths[c], '-');
    }
    out += format_line(sep);
    for (const auto& row : rows)
    {
        out += format_line(row);
    }
    return out;
}

}
