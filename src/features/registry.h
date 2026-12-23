#pragma once

#include "engine/diagnostics/crash.h"
#include "engine/diagnostics/metrics.h"
#include "engine/feedback/feedback.h"
#include "engine/settings/video_settings.h"
#include "features/rewind/rewind.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace runtime
{
class Machine;
class OverlayRegistry;
}

namespace runtime
{

struct Settings;
class DiskWorker;

struct FeatureVBlankContext
{
    std::int64_t frame = 0;
    std::uint64_t vsync = 0U;
    bool presented = false;
    bool before_step = false;
};

class IFeature
{
public:
    virtual ~IFeature() = default;

    [[nodiscard]] virtual std::string_view Name() const noexcept = 0;

    [[nodiscard]] virtual bool VanillaDisabled() const noexcept { return true; }

    [[nodiscard]] virtual bool IsEnabled() const noexcept { return false; }

    virtual void Enable() {}

    // A failed start must be safe to clean up with Disable().
    [[nodiscard]] virtual bool Start()
    {
        Enable();
        return true;
    }

    virtual void Disable() {}

    void SetEnabled(bool enabled)
    {
        if (enabled)
        {
            Enable();
        }
        else
        {
            Disable();
        }
    }

    virtual void OnVBlank(const FeatureVBlankContext& ctx) { (void)ctx; }

    virtual void OnSettings(const Settings& settings) { (void)settings; }

    [[nodiscard]] virtual std::size_t HeapBytes() const noexcept { return 0U; }
};

class CFeatureRegistry
{
public:
    [[nodiscard]] bool Register(IFeature& feature);

    [[nodiscard]] bool Start(IFeature& feature, bool vanilla = false);

    [[nodiscard]] bool EnableAll(bool vanilla);

    void DisableAll();

    void OnVBlankAll(const FeatureVBlankContext& ctx);

    void OnSettingsAll(const Settings& settings, bool vanilla);

    [[nodiscard]] IFeature* Find(std::string_view name) const noexcept;

    [[nodiscard]] std::size_t Size() const noexcept { return m_features.size(); }

    [[nodiscard]] std::span<IFeature* const> Registered() const noexcept { return m_features; }

    [[nodiscard]] std::size_t EnabledCount() const noexcept;

    [[nodiscard]] std::size_t TotalHeapBytes() const noexcept;

private:
    void Track(IFeature& feature);
    void Stop(IFeature& feature);
    void RebuildActiveOrdered();

    std::vector<IFeature*> m_features;
    std::vector<IFeature*> m_cleanup;
    std::vector<IFeature*> m_active_ordered;
    bool m_start_failed = false;
};

class CFlagFeature : public IFeature
{
public:
    [[nodiscard]] bool IsEnabled() const noexcept final { return m_enabled; }

    void Enable() override { m_enabled = true; }

    void Disable() override { m_enabled = false; }

protected:
    void SetFlag(bool enabled) noexcept { m_enabled = enabled; }

private:
    bool m_enabled = false;
};

class CRewindFeature final : public IFeature
{
public:
    explicit CRewindFeature(core::RewindConfig config = {}) noexcept : m_config(config) {}

    [[nodiscard]] std::string_view Name() const noexcept override { return "rewind"; }

    [[nodiscard]] bool VanillaDisabled() const noexcept override { return true; }

    [[nodiscard]] bool IsEnabled() const noexcept override { return m_buffer != nullptr; }

    void Enable() override;

    void Disable() override;

    void OnSettings(const Settings& settings) override;

    void SetAllowAsyncCompress(bool allowed) noexcept;

    [[nodiscard]] std::size_t HeapBytes() const noexcept override;

    [[nodiscard]] core::RewindBuffer* Buffer() noexcept { return m_buffer.get(); }

    [[nodiscard]] const core::RewindBuffer* Buffer() const noexcept { return m_buffer.get(); }

private:
    core::RewindConfig m_config{};
    bool m_allow_async = false;
    std::unique_ptr<core::RewindBuffer> m_buffer;
};

class CCrashRecorderFeature final : public IFeature
{
public:
    void Configure(CrashReporterConfig config) { m_config = std::move(config); }

    [[nodiscard]] std::string_view Name() const noexcept override { return "crash_recorder"; }

    [[nodiscard]] bool VanillaDisabled() const noexcept override { return false; }

    [[nodiscard]] bool IsEnabled() const noexcept override { return m_reporter != nullptr; }

    void Enable() override;

    void Disable() override;

    [[nodiscard]] std::size_t HeapBytes() const noexcept override;

    [[nodiscard]] CCrashReporter* Reporter() noexcept { return m_reporter.get(); }

    [[nodiscard]] const CCrashReporter* Reporter() const noexcept { return m_reporter.get(); }

private:
    CrashReporterConfig m_config{};
    std::unique_ptr<CCrashReporter> m_reporter;
};

class CHudFeature final : public IFeature
{
public:
    [[nodiscard]] std::string_view Name() const noexcept override { return "hud"; }

    [[nodiscard]] bool VanillaDisabled() const noexcept override { return false; }

    [[nodiscard]] bool IsEnabled() const noexcept override { return m_metrics != nullptr; }

    void Enable() override;

    void Disable() override;

    void OnSettings(const Settings& settings) override;

    [[nodiscard]] std::size_t HeapBytes() const noexcept override;

    [[nodiscard]] MetricsTracker* Metrics() noexcept { return m_metrics.get(); }

    [[nodiscard]] const MetricsTracker* Metrics() const noexcept { return m_metrics.get(); }

private:
    std::unique_ptr<MetricsTracker> m_metrics;
};

class CFastForwardFeature final : public CFlagFeature
{
public:
    [[nodiscard]] std::string_view Name() const noexcept override { return "fast_forward"; }
};

class CInputDisplayFeature final : public CFlagFeature
{
public:
    [[nodiscard]] std::string_view Name() const noexcept override { return "input_display"; }

    void OnSettings(const Settings& settings) override;
};

class CScreenshotFeature final : public CFlagFeature
{
public:
    [[nodiscard]] std::string_view Name() const noexcept override { return "screenshot"; }

    [[nodiscard]] bool VanillaDisabled() const noexcept override { return false; }
};

class CWidescreenFeature final : public IFeature
{
public:
    static constexpr int kDefaultAspectMode = 4;
    static constexpr int kExtraColsOff = 0;
    static constexpr int kExtraCols16x10 = 32;
    static constexpr int kExtraCols16x9 = 54;
    static constexpr int kExtraCols21x9 = 120;
    static constexpr int kExtraCols32x10 = 224;
    static constexpr int kExtraCols32x9 = 267;
    static constexpr int kExtraColsAuto = -1;
    static constexpr int kExtraCols18x9 = 80;

    using ApplyFn = void (*)(int aspect_mode, int extra_cols);

    [[nodiscard]] static int ExtraColsForMode(int mode) noexcept;

    void BindApply(ApplyFn fn) noexcept { m_apply = fn; }

    [[nodiscard]] std::string_view Name() const noexcept override { return "widescreen"; }

    [[nodiscard]] bool IsEnabled() const noexcept override
    {
        return m_aspect_mode != kDefaultAspectMode || m_widescreen_mode != 0;
    }

    void Disable() override;

    void OnSettings(const Settings& settings) override;

    [[nodiscard]] int ExtraCols() const noexcept { return ExtraColsForMode(m_widescreen_mode); }

private:
    ApplyFn m_apply = nullptr;
    int m_aspect_mode = kDefaultAspectMode;
    int m_widescreen_mode = 0;
};

struct VideoFilterState
{
    int texture_filter = 0;
    int pixel_art_smoothing = 0;
    int texture_policy = 0;
    int output_filter = 1;
    int post_aa_mode = 0;
    int display_effect = 0;
    int radiance_cascades = 0;
    bool radiance_all_lighting = false;
    int soft_shadows = 0;
    int light_intensity = 65;
    int light_reach = 80;
    int shadow_strength = 80;
    int ambient_occlusion = 0;
    int rim_lighting = 0;
    int light_shafts = 0;
    int ambient_particles = 0;
    bool environment_light = false;
    int water_effects = 0;
    int footstep_particles = 0;
    int day_night_cycle = 0;
    int weather = 0;
    int color_grade = 0;
    int mist = 0;
    int depth_fog = 0;
    int scene_detail = 0;
    int surface_sheen = 0;
    int bloom = 0;
    int contact_shadows = 0;
    int pbr_micro_relief = 0;
    int dynamic_caustics = 0;
    int spell_impact_fx = 0;
    int cinematic_vignette = 0;
    int sprite_lighting = 0;
    int spell_particles = 0;
    int spell_geometry_polish = 0;
    int gi_bounce = 0;
    int character_micro_fx = 0;
    int transition_polish = 0;
    int reactive_world_light = 0;
    int pbr_shading = 0;
    int shadow_maps = 0;
    int combat_particles = 0;
    int status_aura_fx = 0;
    int battle_modern_fx = 0;
    int experimental_pbr_mode = 0;
    int experimental_shadow_mode = 0;
    int experimental_spell_aura_mode = 0;
    int yoshikawa_style = 0;
    int depth_of_field = 0;
    int cas_sharpness = 0;
    int aa_mode = 0;
    int dither_mode = 0;
    bool color_24bit = false;
    bool chroma_smooth = false;
    bool linear_filter = false;
};

class CVideoFiltersFeature final : public IFeature
{
public:
    static constexpr int kDefaultOutputFilter = 1;

    using ApplyFn = void (*)(const VideoFilterState& state);

    void BindApply(ApplyFn fn) noexcept { m_apply = fn; }

    [[nodiscard]] std::string_view Name() const noexcept override { return "video_filters"; }

    [[nodiscard]] bool IsEnabled() const noexcept override
    {
        return m_state.texture_filter != 0 || m_state.pixel_art_smoothing != 0 ||
               m_state.texture_policy != 0 || m_state.output_filter != kDefaultOutputFilter ||
               m_state.post_aa_mode != 0 || m_state.display_effect != 0 ||
               m_state.radiance_cascades != 0 || m_state.soft_shadows != 0 ||
               m_state.ambient_occlusion != 0 || m_state.rim_lighting != 0 ||
               m_state.light_shafts != 0 || m_state.ambient_particles != 0 ||
               m_state.environment_light || m_state.water_effects != 0 ||
               m_state.footstep_particles != 0 || m_state.day_night_cycle != 0 ||
               m_state.weather != 0 || m_state.color_grade != 0 || m_state.mist != 0 ||
               m_state.depth_fog != 0 || m_state.scene_detail != 0 || m_state.surface_sheen != 0 ||
               m_state.bloom != 0 || m_state.depth_of_field != 0 || m_state.contact_shadows != 0 ||
               m_state.pbr_micro_relief != 0 || m_state.dynamic_caustics != 0 ||
               m_state.spell_impact_fx != 0 || m_state.cinematic_vignette != 0 ||
               m_state.sprite_lighting != 0 || m_state.spell_particles != 0 ||
               m_state.spell_geometry_polish != 0 || m_state.gi_bounce != 0 ||
               m_state.character_micro_fx != 0 || m_state.transition_polish != 0 ||
               m_state.reactive_world_light != 0 || m_state.pbr_shading != 0 ||
               m_state.shadow_maps != 0 || m_state.combat_particles != 0 ||
               m_state.status_aura_fx != 0 || m_state.battle_modern_fx != 0 ||
               m_state.experimental_pbr_mode != 0 || m_state.experimental_shadow_mode != 0 ||
               m_state.experimental_spell_aura_mode != 0 || m_state.cas_sharpness != 0 ||
               m_state.aa_mode != 0 || m_state.dither_mode != 0 || m_state.color_24bit ||
               m_state.chroma_smooth || m_state.linear_filter;
    }

    void Disable() override;

    void OnSettings(const Settings& settings) override;

private:
    ApplyFn m_apply = nullptr;
    VideoFilterState m_state{};
};

class CTextureScaleFeature final : public IFeature
{
public:
    using ApplyFn = void (*)(int scale, int algo);

    void BindApply(ApplyFn fn) noexcept { m_apply = fn; }

    [[nodiscard]] std::string_view Name() const noexcept override { return "texture_scale"; }

    [[nodiscard]] bool IsEnabled() const noexcept override { return m_scale > 1; }

    void Disable() override;

    void OnSettings(const Settings& settings) override;

    [[nodiscard]] static int NormalizeScale(int scale) noexcept;

private:
    ApplyFn m_apply = nullptr;
    int m_scale = 0;
    int m_algo = static_cast<int>(platform::TextureScaleAlgo::Mmpx);
};

class CAudioFiltersFeature final : public IFeature
{
public:
    using ApplyFn = void (*)(void* user, bool low_pass, int character, const std::string& device);

    void BindApply(ApplyFn fn, void* user) noexcept
    {
        m_apply = fn;
        m_apply_user = user;
    }

    [[nodiscard]] std::string_view Name() const noexcept override { return "audio_filters"; }

    [[nodiscard]] bool IsEnabled() const noexcept override
    {
        return m_low_pass || m_character != 0;
    }

    void Disable() override;

    void OnSettings(const Settings& settings) override;

private:
    ApplyFn m_apply = nullptr;
    void* m_apply_user = nullptr;
    bool m_low_pass = false;
    int m_character = 0;
    std::string m_device;
};

class SnapshotFileWriter
{
public:
    [[nodiscard]] std::size_t HeapBytes() const noexcept;
    [[nodiscard]] std::vector<std::uint8_t>& ScratchBuffer();
    void DiscardScratch() noexcept;
    bool Commit(const std::filesystem::path& path, DiskWorker* worker,
                std::span<const std::uint8_t> bytes);
    bool CommitScratch(const std::filesystem::path& path, DiskWorker* worker);

private:
    std::unique_ptr<std::vector<std::uint8_t>> m_scratch;
};

class CCrashBackupFeature final : public CFlagFeature
{
public:
    static constexpr std::uint64_t kVBlanksPerMinute = 3600U;
    static constexpr std::uint64_t kImageLoadSettleVBlanks = 210U;
    static constexpr std::string_view kMarkerFile = "crash_backup.running";

    void Configure(std::filesystem::path dir);

    [[nodiscard]] std::string_view Name() const noexcept override { return "crash_backup"; }

    void Disable() override;

    void OnSettings(const Settings& settings) override;

    [[nodiscard]] std::size_t HeapBytes() const noexcept override;

    void BeginSession(bool windowed, bool vanilla);

    void EndSession();

    void ResolvePendingRecovery();

    [[nodiscard]] bool HasPendingPrompt() const noexcept { return m_pending_prompt; }

    void ClearPendingPrompt() noexcept { m_pending_prompt = false; }

    [[nodiscard]] const std::filesystem::path& BackupPath() const noexcept { return m_backup_path; }

    [[nodiscard]] const std::filesystem::path& MarkerPath() const noexcept { return m_marker_path; }

    [[nodiscard]] bool MarkerUnwritable() const noexcept
    {
        return m_eligible_session && IsEnabled() && !m_owns_session && !m_recovery_open;
    }

    [[nodiscard]] bool ShouldCapture(std::uint64_t vsync, std::size_t image_count) noexcept;

    [[nodiscard]] std::vector<std::uint8_t>& ScratchBuffer() { return m_writer.ScratchBuffer(); }

    void DiscardScratch() noexcept { m_writer.DiscardScratch(); }

    [[nodiscard]] SnapshotFileWriter& Writer() noexcept { return m_writer; }

    bool CommitCapture(DiskWorker* worker, std::uint64_t vsync, std::size_t image_count);
    void RecordCapture(std::uint64_t vsync, std::size_t image_count) noexcept;

    [[nodiscard]] std::filesystem::path SetAsideFailedBackup();

private:
    std::filesystem::path m_dir;
    std::filesystem::path m_backup_path;
    std::filesystem::path m_marker_path;
    std::filesystem::path m_failed_path;
    SnapshotFileWriter m_writer;
    int m_interval_minutes = 0;
    std::uint64_t m_last_capture_vsync = 0U;
    std::uint64_t m_pending_image_vsync = 0U;
    std::size_t m_seen_image_count = 0U;
    bool m_has_captured = false;
    bool m_pending_image_capture = false;
    bool m_pending_prompt = false;
    bool m_eligible_session = false;
    bool m_owns_session = false;
    bool m_captures_blocked = false;
    bool m_recovery_open = false;

    void ClaimMarker();
};

class CFastStoryFeature final : public CFlagFeature
{
public:
    using ApplyFn = void (*)(int multiplier);

    [[nodiscard]] std::string_view Name() const noexcept override { return "fast_story"; }

    void BindApply(ApplyFn fn) noexcept { m_apply = fn; }

    void SetAllowRevealSkip(bool allow) noexcept { m_allow_reveal_skip = allow; }

    void Disable() override;

    void OnVBlank(const FeatureVBlankContext& ctx) override;

    void OnSettings(const Settings& settings) override;

private:
    ApplyFn m_apply = nullptr;
    int m_message_speed = 1;
    bool m_allow_reveal_skip = true;
};

class CBattleFastForwardFeature final : public CFlagFeature
{
public:
    void ConfigurePrefixes(std::string_view battle_prefix, std::string_view boss_prefix) noexcept;

    [[nodiscard]] std::string_view Name() const noexcept override { return "battle_fast_forward"; }

    void Disable() override;

    void OnSettings(const Settings& settings) override;

    void OnImagesChanged(const runtime::OverlayRegistry& registry);

    [[nodiscard]] bool IsBattleActive() const noexcept { return IsEnabled() && m_in_battle; }

    [[nodiscard]] unsigned ActiveSteps() const noexcept;

    [[nodiscard]] bool IsUncapped() const noexcept;

private:
    std::string_view m_battle_prefix;
    std::string_view m_boss_prefix;
    unsigned m_speed = 4U;
    bool m_in_battle = false;
};

class CLogoSkipFeature final : public CFlagFeature
{
public:
    [[nodiscard]] std::string_view Name() const noexcept override { return "skip_logo"; }

    void BindMachine(runtime::Machine* machine) noexcept;

    void Enable() override;

    void Disable() override;

    void OnSettings(const Settings& settings) override;

private:
    runtime::Machine* m_machine = nullptr;
};

class CAutoSaveAreaFeature final : public CFlagFeature
{
public:
    static constexpr std::uint64_t kAreaSettleVBlanks = 210U;

    void Configure(const std::filesystem::path& data_dir, std::string_view area_prefix);

    [[nodiscard]] std::string_view Name() const noexcept override { return "auto_save_area"; }

    void Disable() override;

    void OnSettings(const Settings& settings) override;

    [[nodiscard]] std::size_t HeapBytes() const noexcept override;

    void OnImagesChanged(const runtime::OverlayRegistry& registry);

    [[nodiscard]] const std::filesystem::path& SavePath() const noexcept { return m_save_path; }

    [[nodiscard]] bool ShouldCapture(std::uint64_t vsync) noexcept;

    [[nodiscard]] SnapshotFileWriter& Writer() noexcept { return m_writer; }

    void MarkCaptured() noexcept { m_pending_capture = false; }

private:
    std::filesystem::path m_save_path;
    std::string_view m_area_prefix;
    std::string m_active_area;
    SnapshotFileWriter m_writer;
    std::uint64_t m_settle_target_vsync = 0U;
    bool m_pending_capture = false;
};

class CFeedbackFeature final : public IFeature
{
public:
    using SetEnabledFn = void (*)(std::uint32_t category_mask);
    using PollFn = bool (*)(runtime::FeedbackEvent& out);
    using ResetFn = void (*)();
    using IsFocusedFn = bool (*)();

    static constexpr std::uint8_t kModRumblePriority = 6U;

    void Bind(IFeedbackSink* sink, SetEnabledFn set_enabled, PollFn poll, ResetFn reset,
              IsFocusedFn is_focused = nullptr) noexcept;
    void SetAllowed(bool allowed) noexcept;
    void SetVisualEffectsLevels(int combat_particles, int battle_modern_fx,
                                int experimental_spell_aura_mode = 0) noexcept;

    [[nodiscard]] std::string_view Name() const noexcept override { return "feedback"; }

    [[nodiscard]] bool VanillaDisabled() const noexcept override { return true; }

    [[nodiscard]] bool IsEnabled() const noexcept override { return m_enabled; }

    void Enable() override;
    void Disable() override;
    void OnSettings(const Settings& settings) override;
    void OnVBlank(const FeatureVBlankContext& ctx) override;

    void StepPaused(std::uint64_t now_ms) noexcept;
    bool Preview(std::uint64_t now_ms) noexcept;
    bool TriggerEvent(const runtime::FeedbackEvent& event) noexcept;
    bool TriggerModRumble(std::uint16_t low, std::uint16_t high, std::uint32_t ms,
                          std::uint64_t now_ms) noexcept;
    void StopAll() noexcept;

    [[nodiscard]] CFeedbackMixer& Mixer() noexcept { return m_mixer; }

    [[nodiscard]] const CFeedbackMixer& Mixer() const noexcept { return m_mixer; }

private:
    void SyncEnabledMask() noexcept;

    CFeedbackMixer m_mixer;
    SetEnabledFn m_set_enabled = nullptr;
    PollFn m_poll = nullptr;
    ResetFn m_reset = nullptr;
    IsFocusedFn m_is_focused = nullptr;
    int m_combat_particles = 0;
    int m_battle_modern_fx = 0;
    int m_experimental_spell_aura_mode = 0;
    bool m_allowed = false;
    bool m_enabled = false;
};

struct FeatureModuleEntry
{
    std::string_view name;
    bool vanilla_off = true;
};

[[nodiscard]] std::span<const FeatureModuleEntry> CompiledFeatureCatalog() noexcept;

[[nodiscard]] std::string FormatFeaturesMarkdown();

}
