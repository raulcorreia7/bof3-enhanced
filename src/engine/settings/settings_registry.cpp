#include "engine/settings/settings_registry.h"

#include "base/text/strings.h"
#include "engine/settings/options.h"
#include "engine/settings/settings_table.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace runtime
{
namespace
{

class SettingsRegistryImpl final : public ISettingsRegistry
{
public:
    SettingsRegistryImpl()
    {
        for (const SettingSpec& spec : SettingsTable())
        {
            m_specs.push_back(&spec);
        }
    }

    [[nodiscard]] const SettingSpec* Find(std::string_view id) const noexcept override
    {
        for (const SettingSpec* spec : m_specs)
        {
            if (spec != nullptr && spec->id == id)
            {
                return spec;
            }
        }
        return nullptr;
    }

    [[nodiscard]] std::span<const SettingSpec* const> RegisteredSpecs() const noexcept override
    {
        return m_specs;
    }

    bool RegisterSpec(const SettingSpec& spec) override
    {
        if (spec.id.empty() || Find(spec.id) != nullptr)
        {
            return false;
        }
        m_specs.push_back(&spec);
        return true;
    }

    void RegisterSchema(std::span<const SettingSpec> specs) override
    {
        for (const SettingSpec& spec : specs)
        {
            (void)RegisterSpec(spec);
        }
    }

    std::uint64_t Subscribe(std::string_view prefix_or_id, SettingChangedCallback callback) override
    {
        if (!callback)
        {
            return 0U;
        }
        const std::uint64_t token = m_next_token++;
        m_observers.push_back({
            .token = token,
            .prefix_or_id = std::string(prefix_or_id),
            .callback = std::move(callback),
        });
        return token;
    }

    void Unsubscribe(std::uint64_t token) noexcept override
    {
        std::erase_if(m_observers, [token](const Observer& obs) { return obs.token == token; });
    }

    void NotifyChanged(std::string_view setting_id) const override
    {
        if (m_observers.empty())
        {
            return;
        }
        const std::vector<Observer> snapshot = m_observers;
        for (const Observer& obs : snapshot)
        {
            if (obs.prefix_or_id.empty() || setting_id.starts_with(obs.prefix_or_id))
            {
                obs.callback(setting_id);
            }
        }
    }

    bool Apply(Settings& settings, std::string_view assignment,
               std::string* error_out) const override
    {
        if (!ApplySettingAssignment(settings, assignment, error_out))
        {
            return false;
        }
        const std::size_t eq = assignment.find('=');
        if (eq != std::string_view::npos)
        {
            const std::string_view key = core::TrimAscii(assignment.substr(0U, eq));
            if (Find(key) != nullptr)
            {
                NotifyChanged(key);
            }
        }
        return true;
    }

private:
    struct Observer
    {
        std::uint64_t token = 0U;
        std::string prefix_or_id;
        SettingChangedCallback callback;
    };

    std::vector<const SettingSpec*> m_specs;
    std::vector<Observer> m_observers;
    std::uint64_t m_next_token = 1U;
};

} // namespace

ISettingsRegistry& DefaultSettingsRegistry() noexcept
{
    static SettingsRegistryImpl s_registry;
    return s_registry;
}

} // namespace runtime
