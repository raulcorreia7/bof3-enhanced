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

enum class Event : std::uint8_t
{
    LoggedIn,
    GameLoaded,
    AchievementUnlocked,
    Error,
};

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

    void Login(const std::string& username, const std::string& token);
    void LoadGame(const std::string& hash);
    [[nodiscard]] bool Ready() const;
    [[nodiscard]] bool Hardcore() const;
    void Frame();
    void Idle();
    void Reset();
    void Unload();
    void Logout();
    [[nodiscard]] std::vector<std::uint8_t> SaveProgress() const;
    [[nodiscard]] bool RestoreProgress(std::span<const std::uint8_t> progress);

private:
    struct State;
    std::unique_ptr<State> m_state;
};
} // namespace achievements
