#pragma once

#include "runtime/module_abi.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace platform::audio
{
class IAudioOutput;
} // namespace platform::audio

namespace psx
{
class IDiscSource;
}

namespace runtime
{
class Machine;
struct FrameSample;
struct Game;
struct RouterOutput;
struct Settings;
} // namespace runtime

namespace ui
{
struct OverlayConfig;
enum class CrashRecoveryChoice : std::uint8_t;

inline constexpr std::uint32_t kUiModuleMagic = 0x55494D44U;
inline constexpr std::uint32_t kUiModuleABIVersion = 1U;
inline constexpr const char* kUiModuleEntrySymbol = "EngineUiModuleInit";
inline constexpr std::string_view kDefaultUiModuleStem = "ui_overlay";

struct UiHotReloadSnapshot
{
    bool menu_open = false;
    bool console_open = false;
    unsigned ff_steps = 1U;
    bool ff_uncapped = false;
};

class IOverlayRuntime
{
public:
    virtual ~IOverlayRuntime() = default;

    virtual void Install(const OverlayConfig& config) = 0;
    virtual void Close() = 0;
    [[nodiscard]] virtual bool IsInstalled() const noexcept = 0;
    [[nodiscard]] virtual CrashRecoveryChoice
    RunCrashRecovery(std::string_view summary, const std::filesystem::path& crash_folder,
                     const std::filesystem::path& resume_zip, bool can_resume) = 0;

    [[nodiscard]] virtual bool IsPaused() const = 0;
    [[nodiscard]] virtual unsigned FastForwardSteps() const = 0;
    [[nodiscard]] virtual bool IsUncappedFastForward() const = 0;

    virtual void ShowMessage(std::string_view message) = 0;
    virtual void ShowToast(std::string_view message, std::string_view style = "info") = 0;
    virtual void PlayCue(std::string_view cue) = 0;
    virtual void StepPaused() = 0;
    [[nodiscard]] virtual bool ProcessPendingSaveState() = 0;
    virtual void StepPendingCardSave() = 0;
    [[nodiscard]] virtual bool ApplyCardSavePadOverride(std::uint16_t& pad_port1) noexcept = 0;
    virtual std::uint16_t FilterTitleSettingsPad(std::uint16_t pad) = 0;
    virtual void PollFastForward(const runtime::RouterOutput& router) = 0;
    virtual void AfterVBlank(const runtime::RouterOutput& router, bool presented,
                             const runtime::FrameSample& sample,
                             bool allow_rewind_capture = true) = 0;
    virtual void ResetRewindHistory(std::uint64_t current_vsync) = 0;

    [[nodiscard]] virtual UiHotReloadSnapshot CaptureHotReloadState() const noexcept = 0;
    virtual void RestoreHotReloadState(const UiHotReloadSnapshot& state) noexcept = 0;
};

struct UiModuleHost
{
    std::uint32_t magic = kUiModuleMagic;
    std::uint32_t abi_version = kUiModuleABIVersion;
    std::size_t struct_size = sizeof(UiModuleHost);
};

using UiDiscCheck = std::function<std::string(const std::filesystem::path&)>;

struct UiModuleDescriptor
{
    std::uint32_t magic = 0U;
    std::uint32_t abi_version = 0U;
    std::size_t struct_size = 0U;
    const char* module_id = nullptr;
    const char* module_version = nullptr;

    IOverlayRuntime* (*create_overlay)() = nullptr;
    void (*destroy_overlay)(IOverlayRuntime*) = nullptr;
    void (*apply_runtime_settings)(const runtime::Settings& settings,
                                   platform::audio::IAudioOutput* audio) = nullptr;
    void (*sync_restored_rng)(runtime::Machine& machine, runtime::Settings* settings,
                              bool vanilla) = nullptr;
    std::string (*wrong_disc_sentence)(const std::optional<std::string>& found,
                                       const runtime::Game& game,
                                       std::string_view reason) = nullptr;
    bool (*ask_for_disc)(const runtime::Game& game, std::string_view message,
                         const UiDiscCheck& check, const std::filesystem::path& settings_file,
                         runtime::Settings* settings) = nullptr;
    void (*show_fatal)(const runtime::Game& game, std::string_view sentence) = nullptr;
    void (*run_boot_fatal)(const runtime::Game& game, std::string_view sentence,
                           const std::filesystem::path& log_path) = nullptr;
    void (*on_shutdown)() = nullptr;
};

using UiModuleInitFn = bool (*)(const UiModuleHost* host, UiModuleDescriptor* out);

[[nodiscard]] const UiModuleDescriptor& StaticUiModuleDescriptor() noexcept;

} // namespace ui
