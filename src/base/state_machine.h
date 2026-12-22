#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace core
{

/// Minimal state tracker that enforces a transition predicate, records error text, and counts
/// revisions. Reuse it instead of hand-rolling state/error/revision triplets.
template <typename State, auto CanMove> class StateMachine
{
public:
    constexpr StateMachine() = default;

    explicit constexpr StateMachine(State initial) noexcept
        : m_current(initial), m_previous(initial)
    {
    }

    [[nodiscard]] constexpr State Current() const noexcept { return m_current; }

    [[nodiscard]] constexpr State Previous() const noexcept { return m_previous; }

    [[nodiscard]] constexpr std::uint64_t Revision() const noexcept { return m_revision; }

    [[nodiscard]] const std::string& Error() const noexcept { return m_error; }

    [[nodiscard]] constexpr bool CanTransition(State next) const noexcept
    {
        return CanMove(m_current, next);
    }

    [[nodiscard]] bool Transition(State next, std::string_view error = {})
    {
        if (!CanTransition(next))
        {
            return false;
        }
        m_previous = m_current;
        m_current = next;
        m_error = std::string(error);
        ++m_revision;
        return true;
    }

    void Reset(State initial = {})
    {
        m_current = initial;
        m_previous = initial;
        m_error.clear();
        ++m_revision;
    }

private:
    State m_current{};
    State m_previous{};
    std::uint64_t m_revision = 0U;
    std::string m_error{};
};

} // namespace core
