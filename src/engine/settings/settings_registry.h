#pragma once

#include <cstdint>
#include <functional>
#include <span>
#include <string_view>

namespace runtime
{
struct SettingSpec;
struct Settings;

using SettingChangedCallback = std::function<void(std::string_view setting_id)>;

// Schema registration and change observation contract for domain settings slices.
class ISettingsRegistry
{
public:
    virtual ~ISettingsRegistry() = default;

    [[nodiscard]] virtual const SettingSpec* Find(std::string_view id) const noexcept = 0;
    [[nodiscard]] virtual std::span<const SettingSpec* const> RegisteredSpecs() const noexcept = 0;
    virtual bool RegisterSpec(const SettingSpec& spec) = 0;
    virtual void RegisterSchema(std::span<const SettingSpec> specs) = 0;
    virtual std::uint64_t Subscribe(std::string_view prefix_or_id,
                                    SettingChangedCallback callback) = 0;
    virtual void Unsubscribe(std::uint64_t token) noexcept = 0;
    virtual void NotifyChanged(std::string_view setting_id) const = 0;
    virtual bool Apply(Settings& settings, std::string_view assignment,
                       std::string* error_out = nullptr) const = 0;
};

[[nodiscard]] ISettingsRegistry& DefaultSettingsRegistry() noexcept;

} // namespace runtime
