#include "features/achievements/client.h"

#include <array>
#include <cstdint>
#include <memory>
#include <rc_api_request.h>
#include <rc_client.h>
#include <rc_consoles.h>
#include <rc_error.h>
#include <rc_export.h>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace achievements
{
namespace
{
// A transport can finish synchronously or retain a completion for later. The
// upstream client consumes its response data exactly once, even after shutdown.
struct Pending
{
    rc_client_server_callback_t callback = nullptr;
    void* data = nullptr;

    void Finish(const Response& response)
    {
        if (const auto complete = std::exchange(callback, nullptr))
        {
            const rc_api_server_response_t reply{
                response.body.c_str(), response.body.size(),
                response.status > 0 ? response.status : RC_API_SERVER_RESPONSE_CLIENT_ERROR};
            complete(&reply, data);
        }
    }

    ~Pending() { Finish({}); }
};

std::string Agent(rc_client_t* client)
{
    constexpr auto kClauseSize = 128U;
    std::array<char, kClauseSize> clause{};
    rc_client_get_user_agent_clause(client, clause.data(), clause.size());
    return std::string("bof3-port/" ACHIEVEMENTS_RA_VERSION " ") + clause.data();
}

bool ValidHash(std::string_view hash)
{
    constexpr auto kHashSize = 32U;
    return hash.size() == kHashSize &&
           hash.find_first_not_of("0123456789abcdefABCDEF") == std::string_view::npos;
}

bool HasCompatibleGame(rc_client_t* handle)
{
    const auto* game = handle ? rc_client_get_game_info(handle) : nullptr;
    return game != nullptr && game->id != 0U && game->console_id == RC_CONSOLE_PLAYSTATION;
}

bool HasSignedInUser(rc_client_t* handle)
{
    return handle != nullptr && rc_client_get_user_info(handle) != nullptr;
}
} // namespace

struct Client::Impl
{
    ReadMemory read;
    Transport transport;
    Notify notify;
    rc_client_t* handle = nullptr;
    State phase = State::Offline;
    bool hardcore = false;
    std::string username;
    std::string game_title;

    bool TransitionTo(State next) noexcept
    {
        if (!CanTransition(phase, next))
        {
            return false;
        }
        phase = next;
        return true;
    }

    void Emit(Event event, std::string_view text) const
    {
        if (notify)
        {
            notify(event, text);
        }
    }

    void SyncActivePhase() noexcept
    {
        if (HasSignedInUser(handle) && HasCompatibleGame(handle))
        {
            (void)TransitionTo(State::Active);
        }
        else if (HasSignedInUser(handle))
        {
            (void)TransitionTo(State::Ready);
        }
    }

    static Impl& Get(rc_client_t* client)
    {
        return *static_cast<Impl*>(rc_client_get_userdata(client));
    }

    static std::uint32_t RC_CCONV Read(std::uint32_t address, std::uint8_t* bytes,
                                       std::uint32_t size, rc_client_t* client)
    {
        const auto& reader = Get(client).read;
        return reader && reader(address, {bytes, size}) == size ? size : 0U;
    }

    static void RC_CCONV Send(const rc_api_request_t* request, rc_client_server_callback_t callback,
                              void* data, rc_client_t* client)
    {
        auto pending = std::make_shared<Pending>();
        pending->callback = callback;
        pending->data = data;
        const auto& send = Get(client).transport;
        if (!send || request->url == nullptr || request->post_data == nullptr ||
            !std::string_view(request->url).starts_with("https://retroachievements.org/") ||
            std::string_view(request->post_data).starts_with("r=submitlbentry&"))
        {
            return;
        }
        send({request->url, request->post_data, request->content_type ? request->content_type : "",
              Agent(client)},
             [pending](const Response& response) { pending->Finish(response); });
    }

    static void RC_CCONV OnEvent(const rc_client_event_t* event, rc_client_t* client)
    {
        auto& self = Get(client);
        if (event->type == RC_CLIENT_EVENT_ACHIEVEMENT_TRIGGERED && event->achievement)
        {
            self.Emit(Event::AchievementUnlocked,
                      event->achievement->title ? event->achievement->title : "");
        }
        else if (event->type == RC_CLIENT_EVENT_SERVER_ERROR)
        {
            (void)self.TransitionTo(State::Error);
            self.Emit(Event::Error, "Achievement service request failed");
        }
    }

    static void RC_CCONV OnLogin(int result, const char* /*message*/, rc_client_t* client,
                                 void* /*userdata*/)
    {
        auto& self = Get(client);
        if (result == RC_OK)
        {
            const auto* user = rc_client_get_user_info(client);
            self.username = (user != nullptr && user->display_name != nullptr) ? user->display_name
                                                                               : self.username;
            (void)self.TransitionTo(State::Ready);
            self.SyncActivePhase();
            self.Emit(Event::LoggedIn, self.username.empty() ? "Signed in" : self.username);
        }
        else if (result != RC_ABORTED)
        {
            (void)self.TransitionTo(State::Error);
            self.Emit(Event::Error, "Achievement sign-in failed");
        }
    }

    static void RC_CCONV OnLoad(int result, const char* /*message*/, rc_client_t* client,
                                void* /*userdata*/)
    {
        auto& self = Get(client);
        const auto* game = rc_client_get_game_info(client);
        if (result == RC_OK && game && game->console_id == RC_CONSOLE_PLAYSTATION)
        {
            self.game_title = game->title ? game->title : "";
            self.SyncActivePhase();
            self.Emit(Event::GameLoaded, self.game_title);
        }
        else if (result != RC_ABORTED)
        {
            self.game_title.clear();
            (void)self.TransitionTo(State::Error);
            self.Emit(Event::Error, "No compatible achievement set");
        }
    }
};

Client::Client(ReadMemory read, Transport transport, Notify notify)
    : m_impl(std::make_unique<Impl>())
{
    m_impl->read = std::move(read);
    m_impl->transport = std::move(transport);
    m_impl->notify = std::move(notify);
    m_impl->handle = rc_client_create(Impl::Read, Impl::Send);
    if (m_impl->handle)
    {
        rc_client_set_hardcore_enabled(m_impl->handle, 0);
        rc_client_set_userdata(m_impl->handle, m_impl.get());
        rc_client_set_allow_background_memory_reads(m_impl->handle, 0);
        rc_client_set_event_handler(m_impl->handle, Impl::OnEvent);
        m_impl->phase = State::Offline;
    }
    else
    {
        m_impl->phase = State::Disabled;
    }
}

Client::~Client()
{
    rc_client_destroy(m_impl->handle);
}

void Client::SetEnabled(bool enabled)
{
    if (!m_impl->handle)
    {
        return;
    }
    if (!enabled)
    {
        Unload();
        Logout();
        (void)m_impl->TransitionTo(State::Disabled);
        return;
    }
    if (m_impl->phase == State::Disabled || m_impl->phase == State::Error)
    {
        (void)m_impl->TransitionTo(State::Offline);
    }
}

void Client::SetHardcore(bool hardcore)
{
    m_impl->hardcore = hardcore;
    if (m_impl->handle)
    {
        rc_client_set_hardcore_enabled(m_impl->handle, hardcore ? 1 : 0);
    }
}

void Client::Login(const std::string& username, const std::string& token)
{
    if (!m_impl->handle || m_impl->phase == State::Disabled)
    {
        m_impl->Emit(Event::Error, "Achievements are disabled");
        return;
    }
    if (username.empty() || token.empty() || username.contains('\0') || token.contains('\0'))
    {
        (void)m_impl->TransitionTo(State::Error);
        m_impl->Emit(Event::Error, "Missing or invalid sign-in details");
        return;
    }
    m_impl->username = username;
    if (m_impl->phase == State::Error)
    {
        (void)m_impl->TransitionTo(State::Offline);
    }
    (void)m_impl->TransitionTo(State::LoggingIn);
    rc_client_begin_login_with_token(m_impl->handle, username.c_str(), token.c_str(), Impl::OnLogin,
                                     nullptr);
}

void Client::LoadGame(const std::string& hash)
{
    if (!m_impl->handle || !ValidHash(hash))
    {
        Unload();
        (void)m_impl->TransitionTo(State::Error);
        m_impl->Emit(Event::Error, "Invalid disc hash");
        return;
    }
    rc_client_begin_load_game(m_impl->handle, hash.c_str(), Impl::OnLoad, nullptr);
}

State Client::CurrentState() const noexcept
{
    return m_impl->phase;
}

bool Client::Ready() const
{
    return m_impl->phase == State::Active && HasCompatibleGame(m_impl->handle) &&
           HasSignedInUser(m_impl->handle);
}

bool Client::Hardcore() const
{
    return m_impl->handle != nullptr && rc_client_get_hardcore_enabled(m_impl->handle) != 0;
}

std::string_view Client::GameTitle() const noexcept
{
    return m_impl->game_title;
}

std::string_view Client::Username() const noexcept
{
    return m_impl->username;
}

void Client::Frame()
{
    if (Ready())
    {
        rc_client_do_frame(m_impl->handle);
    }
    else
    {
        Idle();
    }
}

void Client::Idle()
{
    if (m_impl->handle)
    {
        rc_client_idle(m_impl->handle);
    }
}

void Client::Reset()
{
    if (Ready())
    {
        rc_client_reset(m_impl->handle);
    }
}

void Client::Unload()
{
    if (m_impl->handle)
    {
        rc_client_unload_game(m_impl->handle);
    }
    m_impl->game_title.clear();
    if (m_impl->phase == State::Active)
    {
        (void)m_impl->TransitionTo(HasSignedInUser(m_impl->handle) ? State::Ready : State::Offline);
    }
}

void Client::Logout()
{
    if (m_impl->handle)
    {
        rc_client_logout(m_impl->handle);
    }
    m_impl->game_title.clear();
    m_impl->username.clear();
    const bool was_active = m_impl->phase != State::Disabled && m_impl->phase != State::Offline;
    (void)m_impl->TransitionTo(State::Offline);
    if (was_active)
    {
        m_impl->Emit(Event::LoggedOut, "Signed out");
    }
}

std::vector<std::uint8_t> Client::SaveProgress() const
{
    if (!Ready() || Hardcore())
    {
        return {};
    }
    std::vector<std::uint8_t> data(rc_client_progress_size(m_impl->handle));
    if (!data.empty() &&
        rc_client_serialize_progress_sized(m_impl->handle, data.data(), data.size()) != RC_OK)
    {
        return {};
    }
    return data;
}

bool Client::RestoreProgress(std::span<const std::uint8_t> progress)
{
    if (!Ready() || Hardcore() || progress.empty())
    {
        return false;
    }
    return rc_client_deserialize_progress_sized(m_impl->handle, progress.data(), progress.size()) ==
           RC_OK;
}
} // namespace achievements
