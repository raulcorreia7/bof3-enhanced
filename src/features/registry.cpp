#include "features/registry.h"

#if BOF3_FEATURE_CRASH_BACKUP
#include "base/fs.h"
#include "base/os.h"
#endif
#if BOF3_FEATURE_REWIND
#include "features/rewind/rewind.h"
#endif
#if BOF3_FEATURE_CRASH_RECORDER
#include "runtime/diagnostics/crash.h"
#endif
#if BOF3_FEATURE_HUD
#include "runtime/diagnostics/metrics.h"
#endif
#include "runtime/settings/options.h"
#if BOF3_FEATURE_CRASH_BACKUP || BOF3_FEATURE_AUTO_SAVE_AREA
#include "base/worker.h"
#include "runtime/saves/saves.h"
#endif
#if BOF3_FEATURE_BATTLE_FAST_FORWARD || BOF3_FEATURE_AUTO_SAVE_AREA
#include "runtime/images.h"
#include "runtime/overlay_registry.h"
#endif
#if BOF3_FEATURE_SKIP_LOGO
#include "base/math.h"
#include "runtime/machine.h"
#endif

#include <algorithm>
#include <array>
#include <cstddef>
#if BOF3_FEATURE_CRASH_BACKUP || BOF3_FEATURE_AUTO_SAVE_AREA
#include <cstdint>
#include <filesystem>
#endif
#if BOF3_FEATURE_REWIND || BOF3_FEATURE_CRASH_RECORDER || BOF3_FEATURE_HUD ||                      \
    BOF3_FEATURE_CRASH_BACKUP || BOF3_FEATURE_AUTO_SAVE_AREA
#include <memory>
#endif
#include <span>
#include <string>
#include <string_view>
#if BOF3_FEATURE_CRASH_BACKUP
#include <system_error>
#endif
#include <utility>
#include <vector>

namespace engine
{
namespace
{
bool FeatureAllowed(const IFeature& feature, bool vanilla, bool refactored_game)
{
    return (!vanilla || !feature.VanillaDisabled()) &&
           (refactored_game || !feature.NeedsRefactoredGame());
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
#if BOF3_FEATURE_HUD
    {"hud", "BOF3_FEATURE_HUD", false, false},
#endif
#if BOF3_FEATURE_INPUT_DISPLAY
    {"input_display", "BOF3_FEATURE_INPUT_DISPLAY", true, false},
#endif
#if BOF3_FEATURE_SCREENSHOT
    {"screenshot", "BOF3_FEATURE_SCREENSHOT", false, false},
#endif
#if BOF3_FEATURE_CRASH_RECORDER
    {"crash_recorder", "BOF3_FEATURE_CRASH_RECORDER", false, false},
#endif
#if BOF3_FEATURE_REWIND
    {"rewind", "BOF3_FEATURE_REWIND", true, false},
#endif
#if BOF3_FEATURE_FAST_FORWARD
    {"fast_forward", "BOF3_FEATURE_FAST_FORWARD", true, false},
#endif
#if BOF3_FEATURE_BATTLE_FAST_FORWARD
    {"battle_fast_forward", "BOF3_FEATURE_BATTLE_FAST_FORWARD", true, false},
#endif
#if BOF3_FEATURE_CRASH_BACKUP
    {"crash_backup", "BOF3_FEATURE_CRASH_BACKUP", true, false},
#endif
#if BOF3_FEATURE_AUTO_SAVE_AREA
    {"auto_save_area", "BOF3_FEATURE_AUTO_SAVE_AREA", true, false},
#endif
#if BOF3_FEATURE_WIDESCREEN
    {"widescreen", "BOF3_FEATURE_WIDESCREEN", true, false},
#endif
#if BOF3_FEATURE_VIDEO_FILTERS
    {"video_filters", "BOF3_FEATURE_VIDEO_FILTERS", true, false},
#endif
#if BOF3_FEATURE_TEXTURE_SCALE
    {"texture_scale", "BOF3_FEATURE_TEXTURE_SCALE", true, false},
#endif
#if BOF3_FEATURE_AUDIO_FILTERS
    {"audio_filters", "BOF3_FEATURE_AUDIO_FILTERS", true, false},
#endif
#if BOF3_FEATURE_SKIP_LOGO
    {"skip_logo", "BOF3_FEATURE_SKIP_LOGO", true, false},
#endif
#if BOF3_FEATURE_FAST_CD_LOAD
    {"fast_cd_load", "BOF3_FEATURE_FAST_CD_LOAD", true, false},
#endif
#if BOF3_FEATURE_FAST_STORY
    {"fast_story", "BOF3_FEATURE_FAST_STORY", true, false},
#endif
#if BOF3_FEATURE_CHEATS
    {"cheats", "BOF3_FEATURE_CHEATS", true, false},
#endif
    {"", "", false, false},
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
        return false;
    }
    m_features.insert(position, &feature);
    return true;
}

void CFeatureRegistry::Track(IFeature& feature)
{
    if (std::ranges::find(m_cleanup, &feature) == m_cleanup.end())
    {
        m_cleanup.push_back(&feature);
    }
}

void CFeatureRegistry::Stop(IFeature& feature)
{
    const auto position = std::ranges::find(m_cleanup, &feature);
    if (position != m_cleanup.end())
    {
        m_cleanup.erase(position);
        feature.Disable();
    }
}

bool CFeatureRegistry::Start(IFeature& feature, bool vanilla, bool refactored_game)
{
    if (Find(feature.Name()) != &feature || !FeatureAllowed(feature, vanilla, refactored_game))
    {
        return false;
    }

    m_start_failed = false;
    std::erase(m_cleanup, &feature);
    m_cleanup.push_back(&feature);
    if (feature.Start())
    {
        return true;
    }

    m_start_failed = true;
    DisableAll();
    return false;
}

bool CFeatureRegistry::EnableAll(bool vanilla, bool refactored_game)
{
    m_start_failed = false;
    return std::ranges::all_of(m_features,
                               [this, vanilla, refactored_game](IFeature* feature)
                               {
                                   if (FeatureAllowed(*feature, vanilla, refactored_game))
                                   {
                                       return Start(*feature, vanilla, refactored_game);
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
        feature->Disable();
    }
}

void CFeatureRegistry::OnVBlankAll(const FeatureVBlankContext& ctx)
{
    if (m_cleanup.empty() || m_start_failed)
    {
        return;
    }
    for (IFeature* feature : m_features)
    {
        if (feature->IsEnabled() && std::ranges::find(m_cleanup, feature) != m_cleanup.end())
        {
            feature->OnVBlank(ctx);
        }
    }
}

void CFeatureRegistry::OnSettingsAll(const Settings& settings, bool vanilla, bool refactored_game)
{
    if (m_start_failed)
    {
        return;
    }
    for (IFeature* feature : m_features)
    {
        if (!FeatureAllowed(*feature, vanilla, refactored_game))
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
    for (IFeature* feature : m_features)
    {
        if (feature->Name() == name)
        {
            return feature;
        }
    }
    return nullptr;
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

#if BOF3_FEATURE_REWIND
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

void CRewindFeature::OnSettings(const Settings& settings)
{
    constexpr std::size_t kBytesPerMiB = 1024UZ * 1024U;
    const auto mb = std::clamp(settings.rewind_memory_mb, kMinRewindMemoryMb, kMaxRewindMemoryMb);
    m_config.max_memory_bytes = static_cast<std::size_t>(mb) * kBytesPerMiB;
    SetEnabled(settings.rewind_enabled);
    if (m_buffer)
    {
        m_buffer->SetMemoryBudget(m_config.max_memory_bytes);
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
#endif

#if BOF3_FEATURE_CRASH_RECORDER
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
#endif

#if BOF3_FEATURE_HUD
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
    SetEnabled(settings.metrics_hud_mode > 0 || settings.show_fps);
}

std::size_t CHudFeature::HeapBytes() const noexcept
{
    return m_metrics ? sizeof(MetricsTracker) : 0U;
}
#endif

#if BOF3_FEATURE_INPUT_DISPLAY
void CInputDisplayFeature::OnSettings(const Settings& settings)
{
    SetEnabled(settings.input_display);
}
#endif

#if BOF3_FEATURE_WIDESCREEN
int CWidescreenFeature::ExtraColsForMode(int mode) noexcept
{
    constexpr std::array<int, 6> kCols = {kExtraColsOff,  kExtraCols16x10, kExtraCols16x9,
                                          kExtraCols21x9, kExtraColsAuto,  kExtraCols18x9};
    const auto idx =
        static_cast<std::size_t>(core::Clamp(mode, 0, static_cast<int>(kCols.size()) - 1));
    return kCols[idx];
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
#endif

#if BOF3_FEATURE_VIDEO_FILTERS
void CVideoFiltersFeature::Disable()
{
    m_state = VideoFilterState{};
    if (m_apply != nullptr)
    {
        m_apply(m_state);
    }
}

void CVideoFiltersFeature::OnSettings(const Settings& settings)
{
    m_state = VideoFilterState{
        .texture_filter = settings.tex_3d_filter,
        .texture_policy = settings.texture_policy,
        .output_filter = settings.present_shader,
        .post_aa_mode = settings.post_aa_mode,
        .display_effect = settings.display_effect,
        .radiance_cascades = settings.radiance_cascades,
        .soft_shadows = settings.soft_shadows,
        .light_intensity = settings.light_intensity,
        .light_reach = settings.light_reach,
        .shadow_strength = settings.shadow_strength,
        .ambient_occlusion = settings.ambient_occlusion,
        .rim_lighting = settings.rim_lighting,
        .light_shafts = settings.light_shafts,
        .ambient_particles = settings.ambient_particles,
        .environment_light = settings.environment_light,
        .water_effects = settings.water_effects,
        .footstep_particles = settings.footstep_particles,
        .day_night_cycle = settings.day_night_cycle,
        .weather = settings.weather,
        .color_grade = settings.color_grade,
        .mist = settings.mist,
        .scene_detail = settings.scene_detail,
        .aa_mode = settings.aa_mode,
        .dither_mode = settings.dither_mode,
        .color_24bit = settings.color_24bit,
        .chroma_smooth = settings.chroma_smooth,
        .linear_filter = settings.linear_filter,
    };
    if (m_apply != nullptr)
    {
        m_apply(m_state);
    }
}
#endif

#if BOF3_FEATURE_TEXTURE_SCALE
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
    m_algo = 0;
    if (m_apply != nullptr)
    {
        m_apply(0, 0);
    }
}

void CTextureScaleFeature::OnSettings(const Settings& settings)
{
    m_scale = NormalizeScale(settings.texture_scale);
    m_algo = settings.texture_scale_algo;
    if (m_apply != nullptr)
    {
        m_apply(m_scale, m_algo);
    }
}
#endif

#if BOF3_FEATURE_AUDIO_FILTERS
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
#endif

#if BOF3_FEATURE_CRASH_BACKUP || BOF3_FEATURE_AUTO_SAVE_AREA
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
#endif

#if BOF3_FEATURE_CRASH_BACKUP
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
#endif

#if BOF3_FEATURE_FAST_STORY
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
    SetEnabled(m_message_speed != 1);
}
#endif

#if BOF3_FEATURE_BATTLE_FAST_FORWARD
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

void CBattleFastForwardFeature::OnImagesChanged(const machine::OverlayRegistry& registry)
{
    if (!IsEnabled())
    {
        m_in_battle = false;
        return;
    }
    bool found = false;
    for (const machine::ProgramImage* img : registry.Installed())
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
        return kMaxFastForwardSpeed;
    }
    return core::Clamp(m_speed, kMinFastForwardSpeed, kMaxFastForwardSpeed);
}

bool CBattleFastForwardFeature::IsUncapped() const noexcept
{
    return IsBattleActive() && m_speed == kUncappedFastForwardSpeed;
}
#endif

#if BOF3_FEATURE_SKIP_LOGO
void CLogoSkipFeature::BindMachine(machine::Machine* machine) noexcept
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
#endif

#if BOF3_FEATURE_AUTO_SAVE_AREA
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
    SetEnabled(settings.auto_save_area);
}

std::size_t CAutoSaveAreaFeature::HeapBytes() const noexcept
{
    return m_writer.HeapBytes();
}

void CAutoSaveAreaFeature::OnImagesChanged(const machine::OverlayRegistry& registry)
{
    if (!IsEnabled() || m_area_prefix.empty())
    {
        return;
    }
    std::string_view area;
    for (const machine::ProgramImage* img : registry.Installed())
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
#endif

std::span<const FeatureModuleEntry> CompiledFeatureCatalog() noexcept
{
    return {kCompiledFeatures, kCompiledFeatureCount};
}

std::string FormatFeaturesMarkdown()
{
    constexpr std::size_t kCols = 4U;
    constexpr std::array<std::string_view, kCols> kHeaders = {"feature", "cmake option", "default",
                                                              "vanilla"};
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
            std::string("`") + std::string(entry.cmake_option) + "`",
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
