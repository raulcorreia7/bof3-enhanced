#pragma once

#include "engine/native_mod_loader.h"
#include "engine/settings/options.h"
#include "features/mods/mod_catalog.h"
#include "features/mods/mod_profile.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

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
    ~ModManager();

    void SetLocalization(std::shared_ptr<ui::LocalizationLayers> localization) noexcept
    {
        m_localization = std::move(localization);
    }

    void SetNativeHooks(const runtime::NativeHookSeamOps* native_hooks) noexcept
    {
        m_native_hooks = native_hooks;
    }

    void SetAllowNativeMods(bool allow) noexcept
    {
        m_allow_native_mods = allow && !m_vanilla && !m_hardcore;
    }

    [[nodiscard]] bool AllowNativeMods() const noexcept { return m_allow_native_mods; }

    void SetUnrestrictedMods(bool allow) noexcept
    {
        m_unrestricted_mods = allow && !m_vanilla && !m_hardcore;
    }

    [[nodiscard]] bool UnrestrictedMods() const noexcept { return m_unrestricted_mods; }

    [[nodiscard]] std::filesystem::path StorageDir() const noexcept { return m_storage_dir; }

    void SetHardcore(bool hardcore) noexcept
    {
        m_hardcore = hardcore;
        if (m_hardcore)
        {
            m_allow_native_mods = false;
            m_unrestricted_mods = false;
            UnloadNativeMods();
        }
    }

    void SetNativeCacheDir(std::filesystem::path dir) noexcept
    {
        m_native_cache_dir = std::move(dir);
    }

    void UnloadNativeMods() noexcept;

    [[nodiscard]] const std::filesystem::path& SelectionPath() const noexcept
    {
        return m_selection;
    }

    bool Open(const runtime::Options& options, const std::filesystem::path& exe_dir,
              const std::filesystem::path& settings_dir, runtime::Settings& settings,
              runtime::LaunchOverrides& overrides);
    [[nodiscard]] std::string Manifest(bool scripts_only = false) const;
    [[nodiscard]] std::string ActiveModSetToken() const;

    [[nodiscard]] bool CanInstall() const { return !m_directory.empty(); }

    [[nodiscard]] const std::filesystem::path& Directory() const noexcept { return m_directory; }

    bool RefreshScripts(const std::function<bool(std::size_t)>& reload);

    auto TakeChanges() { return std::exchange(m_changes, {}); }

    void ResetSettings(std::size_t index);
    bool Install(std::string_view id, std::span<const std::uint8_t> bytes);
    bool Remove(std::string_view id, runtime::Settings& settings,
                runtime::LaunchOverrides& overrides);
    bool Toggle(std::size_t index, runtime::Settings& settings,
                runtime::LaunchOverrides& overrides);

    [[nodiscard]] const auto& Items() const { return m_items; }

    [[nodiscard]] auto& Items() { return m_items; }

    [[nodiscard]] std::vector<std::filesystem::path> SessionMediaPaths() const;

    [[nodiscard]] std::vector<std::filesystem::path> TexturePackPaths() const;

    [[nodiscard]] std::vector<std::string> Languages() const;

    [[nodiscard]] int LanguageIndex() const noexcept { return m_language_index; }

    [[nodiscard]] bool SelectLanguage(int index);

    bool TakeStartPending() { return m_start_pending && std::exchange(m_start_pending, false); }

    [[nodiscard]] bool HasScripts() const { return m_has_scripts; }

    [[nodiscard]] std::vector<std::size_t> LoadOrder() const;

    [[nodiscard]] bool NeedsConsent(std::size_t index) const;
    bool Consent(std::size_t index);

    [[nodiscard]] int SettingValue(std::size_t index, std::size_t setting) const;
    bool SetSetting(std::size_t index, std::size_t setting, int value);

private:
    void Discover(const std::filesystem::path& override_dir, const std::filesystem::path& exe_dir,
                  const std::filesystem::path& settings_dir);
    void OpenLanguages(const std::filesystem::path& directory, const std::filesystem::path& config);
    bool ApplyLanguage(int index);
    std::shared_ptr<ui::LocalizationLayers> m_localization;
    std::vector<ModPack> m_languages;
    std::filesystem::path m_language_file;
    int m_language_index = 0;
    int m_system_language = 1;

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
    std::vector<InstalledMod> m_items;
    std::filesystem::path m_directory;
    std::filesystem::path m_selection;
    std::filesystem::path m_consent_file;
    std::filesystem::path m_values_file;
    std::filesystem::path m_storage_dir;
    std::set<std::string> m_consent;
    std::set<std::string> m_opted_out;
    std::map<std::string, std::string> m_values;
    ModProfile m_profile;
    std::set<std::pair<std::size_t, std::size_t>> m_changes;
    std::map<std::string, runtime::LoadedNativeMod> m_native_mods;
    std::filesystem::path m_native_cache_dir;
    const runtime::NativeHookSeamOps* m_native_hooks = nullptr;
    bool m_has_scripts = false;
    bool m_start_pending = false;
    bool m_allow_native_mods = false;
    bool m_unrestricted_mods = false;
    bool m_vanilla = false;
    bool m_hardcore = false;
};

#ifdef ENHANCED_PK4
void RegisterPackLoader() noexcept;
#endif
} // namespace modding
