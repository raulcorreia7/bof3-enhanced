#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace achievements
{
struct Request
{
    std::string url;
    std::string post_data;
    std::string content_type;
    std::string user_agent;
};

struct Response
{
    int status = 0;
    std::string body;
};

enum class State : std::uint8_t
{
    Disabled,
    Offline,
    LoggingIn,
    Ready,
    Active,
    Error,
};

enum class Event : std::uint8_t
{
    LoggedIn,
    LoggedOut,
    GameLoaded,
    AchievementUnlocked,
    Error,
};

[[nodiscard]] bool CanTransition(State from, State to) noexcept;
[[nodiscard]] std::string_view StateName(State state) noexcept;

// Requests contain private account data. Never log or persist them. Dispatch each
// completion on the simulation thread, including failures (an empty response).
using Complete = std::function<void(Response)>;
using Transport = std::function<void(Request, Complete)>;
using ReadMemory = std::function<std::size_t(std::uint32_t, std::span<std::uint8_t>)>;
using Notify = std::function<void(Event, std::string_view)>;

// Own one client per session. All calls and notifications run on the simulation thread.
// Notification text is borrowed for the duration of the callback.
class Client
{
public:
    Client(ReadMemory read, Transport transport, Notify notify);
    ~Client();
    Client(const Client&) = delete;
    Client& operator=(const Client&) = delete;
    Client(Client&&) = delete;
    Client& operator=(Client&&) = delete;

    void SetEnabled(bool enabled);
    void SetHardcore(bool hardcore);
    void Login(const std::string& username, const std::string& token);
    void LoadGame(const std::string& hash);
    [[nodiscard]] State CurrentState() const noexcept;
    [[nodiscard]] bool Ready() const;
    [[nodiscard]] bool Hardcore() const;
    [[nodiscard]] std::string_view GameTitle() const noexcept;
    [[nodiscard]] std::string_view Username() const noexcept;
    void Frame();
    void Idle();
    void Reset();
    void Unload();
    void Logout();
    [[nodiscard]] std::vector<std::uint8_t> SaveProgress() const;
    [[nodiscard]] bool RestoreProgress(std::span<const std::uint8_t> progress);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
} // namespace achievements
