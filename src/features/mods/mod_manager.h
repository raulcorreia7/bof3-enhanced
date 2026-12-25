#pragma once

#include "features/mods/mod_catalog.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace runtime
{
struct LaunchOverrides;
struct NativeHookSeamOps;
struct Options;
struct Settings;
} // namespace runtime

namespace ui
{
class LocalizationLayers;
} // namespace ui

namespace modding
{

struct InstalledMod
{
    ModPack pack;
    bool enabled = false;
    bool started = false;
};

// One catalog per session. A pack is inert until the user selects its exact payload.
class ModManager
{
public:
    ModManager();
    ~ModManager();

    ModManager(const ModManager&) = delete;
    ModManager& operator=(const ModManager&) = delete;
    ModManager(ModManager&&) = delete;
    ModManager& operator=(ModManager&&) = delete;

    void SetLocalization(std::shared_ptr<ui::LocalizationLayers> localization) noexcept
    {
        m_localization = std::move(localization);
    }

    void SetNativeHooks(const runtime::NativeHookSeamOps* native_hooks) noexcept;

    void SetAllowNativeMods(bool allow) noexcept;

    [[nodiscard]] bool AllowNativeMods() const noexcept;

    void SetUnrestrictedMods(bool allow) noexcept;

    [[nodiscard]] bool UnrestrictedMods() const noexcept;

    [[nodiscard]] std::filesystem::path StorageDir() const noexcept;

    void SetHardcore(bool hardcore) noexcept;

    void SetNativeCacheDir(std::filesystem::path dir) noexcept;

    void UnloadNativeMods() noexcept;

    [[nodiscard]] const std::filesystem::path& SelectionPath() const noexcept;

    bool Open(const runtime::Options& options, const std::filesystem::path& exe_dir,
              const std::filesystem::path& settings_dir, runtime::Settings& settings,
              runtime::LaunchOverrides& overrides);
    [[nodiscard]] std::string Manifest(bool scripts_only = false) const;
    [[nodiscard]] std::string ActiveModSetToken() const;

    [[nodiscard]] bool CanInstall() const;

    [[nodiscard]] const std::filesystem::path& Directory() const noexcept;

    bool RefreshScripts(const std::function<bool(std::size_t)>& reload);

    [[nodiscard]] std::vector<std::pair<std::size_t, std::size_t>> TakeChanges();

    void ResetSettings(std::size_t index);
    bool Install(std::string_view id, std::span<const std::uint8_t> bytes);
    bool Remove(std::string_view id, runtime::Settings& settings,
                runtime::LaunchOverrides& overrides);
    bool Toggle(std::size_t index, runtime::Settings& settings,
                runtime::LaunchOverrides& overrides);

    [[nodiscard]] const std::vector<InstalledMod>& Items() const noexcept;

    [[nodiscard]] std::vector<InstalledMod>& Items() noexcept;

    [[nodiscard]] std::vector<std::filesystem::path> SessionMediaPaths() const;

    [[nodiscard]] std::vector<std::filesystem::path> TexturePackPaths() const;

    [[nodiscard]] std::vector<std::string> Languages() const;

    [[nodiscard]] int LanguageIndex() const noexcept { return m_language_index; }

    [[nodiscard]] bool SelectLanguage(int index);

    bool TakeStartPending();

    [[nodiscard]] bool HasScripts() const;

    [[nodiscard]] std::vector<std::size_t> LoadOrder() const;

    [[nodiscard]] bool NeedsConsent(std::size_t index) const;
    bool Consent(std::size_t index);

    [[nodiscard]] int SettingValue(std::size_t index, std::size_t setting) const;
    bool SetSetting(std::size_t index, std::size_t setting, int value);

private:
    struct Impl;

    void Discover(const std::filesystem::path& override_dir, const std::filesystem::path& exe_dir,
                  const std::filesystem::path& settings_dir);
    void OpenLanguages(const std::filesystem::path& directory, const std::filesystem::path& config);
    bool ApplyLanguage(int index);

    bool Activate(const runtime::Options& options, runtime::Settings& settings,
                  runtime::LaunchOverrides& overrides);
    [[nodiscard]] bool DependenciesAllow(std::size_t index) const;
    [[nodiscard]] bool
    ReportUnresolved(std::span<const std::pair<std::size_t, bool>> pending) const;
    bool ConflictsWithActive(const ModPack& pack) const;
    bool ApplyNativePlugin(const InstalledMod& item);
    bool ApplyPayload(const InstalledMod& item, runtime::Settings& settings,
                      runtime::LaunchOverrides& overrides);
    bool Change(std::size_t index, runtime::Settings& settings,
                runtime::LaunchOverrides& overrides);
    bool SaveSelection() const;

    std::shared_ptr<ui::LocalizationLayers> m_localization;
    std::vector<ModPack> m_languages;
    std::filesystem::path m_language_file;
    int m_language_index = 0;
    int m_system_language = 1;
    std::unique_ptr<Impl> m_impl;
};

#ifdef ENHANCED_PK4
void RegisterPackLoader() noexcept;
#endif
} // namespace modding
