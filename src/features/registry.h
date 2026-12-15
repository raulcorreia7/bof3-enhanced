#pragma once

#if BOF3_FEATURE_REWIND
#include "features/rewind/rewind.h"
#endif
#if BOF3_FEATURE_CRASH_RECORDER
#include "runtime/diagnostics/crash.h"
#endif
#if BOF3_FEATURE_HUD
#include "runtime/diagnostics/metrics.h"
#endif

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace machine
{
class Machine;
class OverlayRegistry;
}

namespace engine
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

    [[nodiscard]] virtual bool NeedsRefactoredGame() const noexcept { return false; }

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

    [[nodiscard]] bool Start(IFeature& feature, bool vanilla = false, bool refactored_game = false);

    [[nodiscard]] bool EnableAll(bool vanilla, bool refactored_game = false);

    void DisableAll();

    void OnVBlankAll(const FeatureVBlankContext& ctx);

    void OnSettingsAll(const Settings& settings, bool vanilla, bool refactored_game = false);

    [[nodiscard]] IFeature* Find(std::string_view name) const noexcept;

    [[nodiscard]] std::size_t Size() const noexcept { return m_features.size(); }

    [[nodiscard]] std::span<IFeature* const> Registered() const noexcept { return m_features; }

    [[nodiscard]] std::size_t EnabledCount() const noexcept;

    [[nodiscard]] std::size_t TotalHeapBytes() const noexcept;

private:
    void Track(IFeature& feature);
    void Stop(IFeature& feature);

    std::vector<IFeature*> m_features;
    std::vector<IFeature*> m_cleanup;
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

#if BOF3_FEATURE_REWIND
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

    [[nodiscard]] std::size_t HeapBytes() const noexcept override;

    [[nodiscard]] core::RewindBuffer* Buffer() noexcept { return m_buffer.get(); }

    [[nodiscard]] const core::RewindBuffer* Buffer() const noexcept { return m_buffer.get(); }

private:
    core::RewindConfig m_config{};
    std::unique_ptr<core::RewindBuffer> m_buffer;
};
#endif

#if BOF3_FEATURE_CRASH_RECORDER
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
#endif

#if BOF3_FEATURE_HUD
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
#endif

#if BOF3_FEATURE_FAST_FORWARD
class CFastForwardFeature final : public CFlagFeature
{
public:
    [[nodiscard]] std::string_view Name() const noexcept override { return "fast_forward"; }
};
#endif

#if BOF3_FEATURE_INPUT_DISPLAY
class CInputDisplayFeature final : public CFlagFeature
{
public:
    [[nodiscard]] std::string_view Name() const noexcept override { return "input_display"; }

    void OnSettings(const Settings& settings) override;
};
#endif

#if BOF3_FEATURE_SCREENSHOT
class CScreenshotFeature final : public CFlagFeature
{
public:
    [[nodiscard]] std::string_view Name() const noexcept override { return "screenshot"; }

    [[nodiscard]] bool VanillaDisabled() const noexcept override { return false; }
};
#endif

#if BOF3_FEATURE_WIDESCREEN
class CWidescreenFeature final : public IFeature
{
public:
    static constexpr int kDefaultAspectMode = 4;
    static constexpr int kExtraColsOff = 0;
    static constexpr int kExtraCols16x10 = 32;
    static constexpr int kExtraCols16x9 = 54;
    static constexpr int kExtraCols21x9 = 120;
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
#endif

#if BOF3_FEATURE_VIDEO_FILTERS
struct VideoFilterState
{
    int texture_filter = 0;
    int texture_policy = 0;
    int output_filter = 1;
    int post_aa_mode = 0;
    int display_effect = 0;
    int radiance_cascades = 0;
    int soft_shadows = 0;
    int light_intensity = 100;
    int light_reach = 100;
    int shadow_strength = 100;
    bool ambient_occlusion = false;
    bool rim_lighting = false;
    bool light_shafts = false;
    bool ambient_particles = false;
    bool environment_light = false;
    bool water_effects = false;
    bool footstep_particles = false;
    int day_night_cycle = 0;
    int weather = 0;
    int color_grade = 0;
    bool mist = false;
    bool scene_detail = false;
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
        return m_state.texture_filter != 0 || m_state.texture_policy != 0 ||
               m_state.output_filter != kDefaultOutputFilter || m_state.post_aa_mode != 0 ||
               m_state.display_effect != 0 || m_state.radiance_cascades != 0 ||
               m_state.soft_shadows != 0 || m_state.ambient_occlusion || m_state.rim_lighting ||
               m_state.light_shafts || m_state.ambient_particles || m_state.environment_light ||
               m_state.water_effects || m_state.footstep_particles || m_state.day_night_cycle ||
               m_state.weather || m_state.color_grade || m_state.mist || m_state.scene_detail ||
               m_state.aa_mode != 0 || m_state.dither_mode != 0 || m_state.color_24bit ||
               m_state.chroma_smooth || m_state.linear_filter;
    }

    void Disable() override;

    void OnSettings(const Settings& settings) override;

private:
    ApplyFn m_apply = nullptr;
    VideoFilterState m_state{};
};
#endif

#if BOF3_FEATURE_TEXTURE_SCALE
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
    int m_algo = 0;
};
#endif

#if BOF3_FEATURE_AUDIO_FILTERS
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
#endif

#if BOF3_FEATURE_CRASH_BACKUP || BOF3_FEATURE_AUTO_SAVE_AREA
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
#endif

#if BOF3_FEATURE_CRASH_BACKUP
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
#endif

#if BOF3_FEATURE_FAST_STORY
class CFastStoryFeature final : public CFlagFeature
{
public:
    using ApplyFn = void (*)(int multiplier);

    [[nodiscard]] std::string_view Name() const noexcept override { return "fast_story"; }

    void BindApply(ApplyFn fn) noexcept { m_apply = fn; }

    void Disable() override;

    void OnVBlank(const FeatureVBlankContext& ctx) override;

    void OnSettings(const Settings& settings) override;

private:
    ApplyFn m_apply = nullptr;
    int m_message_speed = 1;
};
#endif

#if BOF3_FEATURE_BATTLE_FAST_FORWARD
class CBattleFastForwardFeature final : public CFlagFeature
{
public:
    void ConfigurePrefixes(std::string_view battle_prefix, std::string_view boss_prefix) noexcept;

    [[nodiscard]] std::string_view Name() const noexcept override { return "battle_fast_forward"; }

    void Disable() override;

    void OnSettings(const Settings& settings) override;

    void OnImagesChanged(const machine::OverlayRegistry& registry);

    [[nodiscard]] bool IsBattleActive() const noexcept { return IsEnabled() && m_in_battle; }

    [[nodiscard]] unsigned ActiveSteps() const noexcept;

    [[nodiscard]] bool IsUncapped() const noexcept;

private:
    std::string_view m_battle_prefix;
    std::string_view m_boss_prefix;
    unsigned m_speed = 4U;
    bool m_in_battle = false;
};
#endif

#if BOF3_FEATURE_SKIP_LOGO
class CLogoSkipFeature final : public CFlagFeature
{
public:
    [[nodiscard]] std::string_view Name() const noexcept override { return "skip_logo"; }

    void BindMachine(machine::Machine* machine) noexcept;

    void Enable() override;

    void Disable() override;

    void OnSettings(const Settings& settings) override;

private:
    machine::Machine* m_machine = nullptr;
};
#endif

#if BOF3_FEATURE_AUTO_SAVE_AREA
class CAutoSaveAreaFeature final : public CFlagFeature
{
public:
    static constexpr std::uint64_t kAreaSettleVBlanks = 210U;

    void Configure(const std::filesystem::path& data_dir, std::string_view area_prefix);

    [[nodiscard]] std::string_view Name() const noexcept override { return "auto_save_area"; }

    void Disable() override;

    void OnSettings(const Settings& settings) override;

    [[nodiscard]] std::size_t HeapBytes() const noexcept override;

    void OnImagesChanged(const machine::OverlayRegistry& registry);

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
#endif

struct FeatureModuleEntry
{
    std::string_view name;
    std::string_view cmake_option;
    bool vanilla_off = true;
    bool needs_refactored_game = false;
};

[[nodiscard]] std::span<const FeatureModuleEntry> CompiledFeatureCatalog() noexcept;

[[nodiscard]] std::string FormatFeaturesMarkdown();

}
