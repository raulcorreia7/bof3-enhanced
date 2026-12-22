#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <variant>
#include <vector>

namespace ui
{

using UIValue =
    std::variant<std::monostate, bool, std::int64_t, double, std::string, std::vector<std::string>>;

enum class ViewState : std::uint8_t
{
    Idle = 0,
    Loading = 1,
    Ready = 2,
    Empty = 3,
    Error = 4,
};

[[nodiscard]] std::string_view ViewStateName(ViewState state) noexcept;
[[nodiscard]] bool CanTransitionViewState(ViewState from, ViewState to) noexcept;

struct ViewStateMachine
{
    ViewState state = ViewState::Idle;
    std::string error_message;
    std::uint64_t revision = 0U;

    bool TransitionTo(ViewState next, std::string_view err = {});
    void Reset();

    [[nodiscard]] bool IsIdle() const noexcept { return state == ViewState::Idle; }

    [[nodiscard]] bool IsLoading() const noexcept { return state == ViewState::Loading; }

    [[nodiscard]] bool IsReady() const noexcept { return state == ViewState::Ready; }

    [[nodiscard]] bool IsEmpty() const noexcept { return state == ViewState::Empty; }

    [[nodiscard]] bool IsError() const noexcept { return state == ViewState::Error; }
};

[[nodiscard]] std::string FormatUIValue(const UIValue& value);
[[nodiscard]] bool UIValueTruthy(const UIValue& value) noexcept;

class UIDataStore
{
public:
    UIDataStore() = default;

    void Set(std::string_view key, UIValue value);
    void SetBool(std::string_view key, bool value);
    void SetInt(std::string_view key, std::int64_t value);
    void SetDouble(std::string_view key, double value);
    void SetString(std::string_view key, std::string value);
    void SetList(std::string_view key, std::vector<std::string> value);

    [[nodiscard]] const UIValue* Get(std::string_view key) const noexcept;
    [[nodiscard]] std::string GetString(std::string_view key, std::string_view fallback = {}) const;
    [[nodiscard]] bool GetBool(std::string_view key, bool fallback = false) const noexcept;
    [[nodiscard]] std::int64_t GetInt(std::string_view key,
                                      std::int64_t fallback = 0) const noexcept;
    [[nodiscard]] double GetDouble(std::string_view key, double fallback = 0.0) const noexcept;
    bool Remove(std::string_view key);
    void Clear();

    [[nodiscard]] std::uint64_t Revision() const noexcept { return m_revision; }

    [[nodiscard]] std::size_t Size() const noexcept { return m_values.size(); }

    [[nodiscard]] std::string Interpolate(std::string_view tmpl) const;
    [[nodiscard]] bool EvalCondition(std::string_view expr) const;

private:
    struct StringHash
    {
        using is_transparent = void;

        [[nodiscard]] std::size_t operator()(std::string_view sv) const noexcept
        {
            return std::hash<std::string_view>{}(sv);
        }
    };

    std::unordered_map<std::string, UIValue, StringHash, std::equal_to<>> m_values;
    std::uint64_t m_revision = 1U;
};

static_assert(static_cast<std::uint8_t>(ViewState::Idle) == 0U &&
              static_cast<std::uint8_t>(ViewState::Loading) == 1U &&
              static_cast<std::uint8_t>(ViewState::Ready) == 2U &&
              static_cast<std::uint8_t>(ViewState::Empty) == 3U &&
              static_cast<std::uint8_t>(ViewState::Error) == 4U);
static_assert(sizeof(ViewState) == 1U);

} // namespace ui
