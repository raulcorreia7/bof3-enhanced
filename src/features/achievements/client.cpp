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
} // namespace

struct Client::State
{
    ReadMemory read;
    Transport transport;
    Notify notify;
    rc_client_t* handle = nullptr;

    void Emit(Event event, std::string_view text) const
    {
        if (notify)
        {
            notify(event, text);
        }
    }

    static State& Get(rc_client_t* client)
    {
        return *static_cast<State*>(rc_client_get_userdata(client));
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
        if (event->type == RC_CLIENT_EVENT_ACHIEVEMENT_TRIGGERED && event->achievement)
        {
            Get(client).Emit(Event::AchievementUnlocked,
                             event->achievement->title ? event->achievement->title : "");
        }
        else if (event->type == RC_CLIENT_EVENT_SERVER_ERROR)
        {
            Get(client).Emit(Event::Error, "Achievement service request failed");
        }
    }

    static void RC_CCONV OnLogin(int result, const char* /*message*/, rc_client_t* client,
                                 void* /*userdata*/)
    {
        if (result == RC_OK)
        {
            Get(client).Emit(Event::LoggedIn, "Signed in");
        }
        else if (result != RC_ABORTED)
        {
            Get(client).Emit(Event::Error, "Achievement sign-in failed");
        }
    }

    static void RC_CCONV OnLoad(int result, const char* /*message*/, rc_client_t* client,
                                void* /*userdata*/)
    {
        const auto* game = rc_client_get_game_info(client);
        if (result == RC_OK && game && game->console_id == RC_CONSOLE_PLAYSTATION)
        {
            Get(client).Emit(Event::GameLoaded, game->title ? game->title : "");
        }
        else if (result != RC_ABORTED)
        {
            Get(client).Emit(Event::Error, "No compatible achievement set");
        }
    }
};

Client::Client(ReadMemory read, Transport transport, Notify notify)
    : m_state(std::make_unique<State>())
{
    m_state->read = std::move(read);
    m_state->transport = std::move(transport);
    m_state->notify = std::move(notify);
    m_state->handle = rc_client_create(State::Read, State::Send);
    if (m_state->handle)
    {
        rc_client_set_hardcore_enabled(m_state->handle, 0);
        rc_client_set_userdata(m_state->handle, m_state.get());
        rc_client_set_allow_background_memory_reads(m_state->handle, 0);
        rc_client_set_event_handler(m_state->handle, State::OnEvent);
    }
}

Client::~Client()
{
    rc_client_destroy(m_state->handle);
}

void Client::Login(const std::string& username, const std::string& token)
{
    if (!m_state->handle || username.empty() || token.empty() || username.contains('\0') ||
        token.contains('\0'))
    {
        m_state->Emit(Event::Error, "Missing or invalid sign-in details");
        return;
    }
    rc_client_begin_login_with_token(m_state->handle, username.c_str(), token.c_str(),
                                     State::OnLogin, nullptr);
}

void Client::LoadGame(const std::string& hash)
{
    if (!m_state->handle || !ValidHash(hash))
    {
        Unload();
        m_state->Emit(Event::Error, "Invalid disc hash");
        return;
    }
    rc_client_begin_load_game(m_state->handle, hash.c_str(), State::OnLoad, nullptr);
}

bool Client::Ready() const
{
    const auto* game = m_state->handle ? rc_client_get_game_info(m_state->handle) : nullptr;
    return game && game->id != 0 && game->console_id == RC_CONSOLE_PLAYSTATION &&
           rc_client_get_user_info(m_state->handle) && !Hardcore();
}

bool Client::Hardcore() const
{
    return m_state->handle && rc_client_get_hardcore_enabled(m_state->handle) != 0;
}

void Client::Frame()
{
    if (Ready())
    {
        rc_client_do_frame(m_state->handle);
    }
    else
    {
        Idle();
    }
}

void Client::Idle()
{
    if (m_state->handle)
    {
        rc_client_idle(m_state->handle);
    }
}

void Client::Reset()
{
    if (Ready())
    {
        rc_client_reset(m_state->handle);
    }
}

void Client::Unload()
{
    if (m_state->handle)
    {
        rc_client_unload_game(m_state->handle);
    }
}

void Client::Logout()
{
    if (m_state->handle)
    {
        rc_client_logout(m_state->handle);
    }
}

std::vector<std::uint8_t> Client::SaveProgress() const
{
    std::vector<std::uint8_t> data(Ready() ? rc_client_progress_size(m_state->handle) : 0);
    if (!data.empty() &&
        rc_client_serialize_progress_sized(m_state->handle, data.data(), data.size()) != RC_OK)
    {
        return {};
    }
    return data;
}

bool Client::RestoreProgress(std::span<const std::uint8_t> progress)
{
    return Ready() && !progress.empty() &&
           rc_client_deserialize_progress_sized(m_state->handle, progress.data(),
                                                progress.size()) == RC_OK;
}
} // namespace achievements
