#include "games/bof3/runtime_lifecycle.h"

#include <cstddef>
#include <string_view>

namespace bof3
{

namespace
{

void InvokeCallback(const LifecycleCallbacks& cb, LifecycleEvent event) noexcept
{
    switch (event)
    {
    case LifecycleEvent::GameLoaded:
        if (cb.on_game_loaded != nullptr)
        {
            cb.on_game_loaded();
        }
        break;
    case LifecycleEvent::SessionReset:
        if (cb.on_session_reset != nullptr)
        {
            cb.on_session_reset();
        }
        break;
    case LifecycleEvent::BattleStart:
        if (cb.on_battle_start != nullptr)
        {
            cb.on_battle_start();
        }
        break;
    case LifecycleEvent::BattleEnd:
        if (cb.on_battle_end != nullptr)
        {
            cb.on_battle_end();
        }
        break;
    case LifecycleEvent::StateRestored:
        if (cb.on_state_restored != nullptr)
        {
            cb.on_state_restored();
        }
        break;
    }
}

} // namespace

bool RuntimeLifecycleRegistry::Register(std::string_view name,
                                        const LifecycleCallbacks& callbacks) noexcept
{
    if (name.empty())
    {
        return false;
    }
    for (std::size_t i = 0U; i < m_count; ++i)
    {
        if (m_entries[i].name == name)
        {
            m_entries[i].callbacks = callbacks;
            return true;
        }
    }
    if (m_count >= m_entries.size())
    {
        return false;
    }
    m_entries[m_count++] = Entry{.name = name, .callbacks = callbacks};
    return true;
}

void RuntimeLifecycleRegistry::Unregister(std::string_view name) noexcept
{
    for (std::size_t i = 0U; i < m_count; ++i)
    {
        if (m_entries[i].name == name)
        {
            for (std::size_t j = i + 1U; j < m_count; ++j)
            {
                m_entries[j - 1U] = m_entries[j];
            }
            m_entries[--m_count] = {};
            return;
        }
    }
}

void RuntimeLifecycleRegistry::Dispatch(LifecycleEvent event) const noexcept
{
    for (std::size_t i = 0U; i < m_count; ++i)
    {
        InvokeCallback(m_entries[i].callbacks, event);
    }
}

void RuntimeLifecycleRegistry::Clear() noexcept
{
    m_entries = {};
    m_count = 0U;
}

RuntimeLifecycleRegistry& ActiveLifecycleRegistry() noexcept
{
    static RuntimeLifecycleRegistry s_registry;
    return s_registry;
}

} // namespace bof3
