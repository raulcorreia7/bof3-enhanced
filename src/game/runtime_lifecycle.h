#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace bof3
{

enum class LifecycleEvent : std::uint8_t
{
    GameLoaded = 0,
    SessionReset,
    BattleStart,
    BattleEnd,
    StateRestored,
};

struct LifecycleCallbacks
{
    void (*on_game_loaded)() = nullptr;
    void (*on_session_reset)() = nullptr;
    void (*on_battle_start)() = nullptr;
    void (*on_battle_end)() = nullptr;
    void (*on_state_restored)() = nullptr;
};

class RuntimeLifecycleRegistry final
{
public:
    static constexpr std::size_t kMaxEntries = 16U;

    bool Register(std::string_view name, const LifecycleCallbacks& callbacks) noexcept;
    void Unregister(std::string_view name) noexcept;
    void Dispatch(LifecycleEvent event) const noexcept;
    void Clear() noexcept;

    [[nodiscard]] std::size_t Count() const noexcept { return m_count; }

private:
    struct Entry
    {
        std::string_view name;
        LifecycleCallbacks callbacks{};
    };

    std::array<Entry, kMaxEntries> m_entries{};
    std::size_t m_count = 0U;
};

RuntimeLifecycleRegistry& ActiveLifecycleRegistry() noexcept;

} // namespace bof3
