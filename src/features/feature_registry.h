#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace runtime
{

struct Settings;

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

} // namespace runtime
