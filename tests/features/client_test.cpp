#include "features/achievements/client.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace
{
using achievements::Client;
using achievements::Complete;
using achievements::Event;
using achievements::Request;
using achievements::Response;

constexpr auto kHash = "00000000000000000000000000000000";
constexpr auto kHttpOk = 200;
constexpr auto kSession = R"({"Success":true,"Unlocks":[],"HardcoreUnlocks":[]})";
constexpr auto kAward =
    R"({"Success":true,"Score":0,"SoftcoreScore":5,"AchievementID":1,"AchievementsRemaining":0})";
constexpr auto kGame = R"({
    "Success":true,"GameId":42,"Title":"Memory probe","ConsoleId":12,
    "ImageIconUrl":"https://example.invalid/Images/1.png","RichPresenceGameId":42,
    "RichPresencePatch":"","Sets":[{
        "AchievementSetId":1,"GameId":42,"Title":null,"Type":"core",
        "ImageIconUrl":"https://example.invalid/Images/1.png","Leaderboards":[],
        "Achievements":[{
            "ID":1,"Title":"First step","Description":"Fixture","Flags":3,"Points":5,
            "MemAddr":"0xH0001=1","Author":"Fixture","BadgeName":"00001","Created":1,"Modified":1
        }]
    }]
})";

int s_failures = 0;

void Check(bool ok, int line)
{
    if (!ok)
    {
        std::fprintf(stderr, "Achievement check failed at line %d\n", line);
        ++s_failures;
    }
}

#define CHECK(expr) Check((expr), __LINE__)

struct Fixture
{
    std::uint8_t value = 0;
    bool mapped = true;
    bool logged_in = false;
    bool loaded = false;
    int requests = 0;
    int notifications = 0;
    int awards = 0;
    int errors = 0;

    [[nodiscard]] std::size_t Read(std::uint32_t address, std::span<std::uint8_t> bytes) const
    {
        if (!mapped || address != 1 || bytes.size() != 1)
        {
            return 0;
        }
        bytes.front() = value;
        return 1;
    }

    Response Respond(const Request& request)
    {
        ++requests;
        CHECK(request.url.starts_with("https://retroachievements.org/"));
        CHECK(request.user_agent.starts_with("bof3-port/"));
        CHECK(request.user_agent.contains("rcheevos/12.5"));
        CHECK(request.content_type.starts_with("application/x-www-form-urlencoded"));
        if (request.post_data.starts_with("r=login2&"))
        {
            CHECK(request.post_data.contains("&t="));
            CHECK(!request.post_data.contains("&p="));
            return {kHttpOk, R"({"Success":true,"User":"Fixture","Score":0,"Token":")" +
                                 std::string(1, 'x') + R"("})"};
        }
        if (request.post_data.starts_with("r=achievementsets&"))
        {
            CHECK(request.post_data.contains(kHash));
            return {kHttpOk, kGame};
        }
        if (request.post_data.starts_with("r=startsession&"))
        {
            CHECK(request.post_data.contains("&h=0&"));
            return {kHttpOk, kSession};
        }
        if (request.post_data.starts_with("r=awardachievement&"))
        {
            CHECK(request.post_data.contains("&h=0&"));
            ++awards;
            return {kHttpOk, kAward};
        }
        CHECK(false);
        return {};
    }

    void Notify(Event event, std::string_view text)
    {
        switch (event)
        {
        case Event::LoggedIn:
            logged_in = true;
            break;
        case Event::LoggedOut:
            logged_in = false;
            break;
        case Event::GameLoaded:
            CHECK(text == "Memory probe");
            loaded = true;
            break;
        case Event::AchievementUnlocked:
            CHECK(text == "First step");
            ++notifications;
            break;
        case Event::Error:
            ++errors;
            break;
        }
    }

    Client MakeClient()
    {
        return {[this](std::uint32_t address, std::span<std::uint8_t> bytes)
                { return Read(address, bytes); },
                [this](const Request& request, const Complete& done) { done(Respond(request)); },
                [this](Event event, std::string_view text) { Notify(event, text); }};
    }
};

void CheckSession()
{
    Fixture fixture;
    auto client = fixture.MakeClient();
    CHECK(!client.Hardcore() && !client.Ready() && fixture.requests == 0);
    client.Login("Fixture", std::string(1, 'x'));
    CHECK(fixture.logged_in);
    client.LoadGame(kHash);
    client.Idle();
    CHECK(fixture.loaded && client.Ready() && !client.Hardcore());
    client.Frame();
    const auto progress = client.SaveProgress();
    CHECK(!progress.empty());
    client.Reset();
    CHECK(client.RestoreProgress(progress));
    fixture.value = 1;
    client.Idle();
    CHECK(fixture.awards == 0);
    client.Frame();
    client.Frame();
    CHECK(fixture.notifications == 1 && fixture.awards == 1 && fixture.errors == 0);
    client.Unload();
    CHECK(!client.Ready() && client.SaveProgress().empty());
    client.Logout();
    CHECK(!client.Hardcore());
}

void CheckUnmappedMemory()
{
    Fixture fixture;
    fixture.mapped = false;
    auto client = fixture.MakeClient();
    client.Login("Fixture", std::string(1, 'x'));
    client.LoadGame(kHash);
    client.Idle();
    client.Frame();
    fixture.value = 1;
    client.Frame();
    CHECK(fixture.awards == 0 && fixture.notifications == 0);
}

void CheckDeferredLogin()
{
    Fixture fixture;
    Complete sign_in;
    Response login;
    Client client([&](std::uint32_t address, std::span<std::uint8_t> bytes)
                  { return fixture.Read(address, bytes); },
                  [&](const Request& request, Complete done)
                  {
                      if (request.post_data.starts_with("r=login2&"))
                      {
                          sign_in = std::move(done);
                          login = fixture.Respond(request);
                          return;
                      }
                      done(fixture.Respond(request));
                  },
                  [&](Event event, std::string_view text) { fixture.Notify(event, text); });
    client.Login("Fixture", std::string(1, 'x'));
    client.LoadGame(kHash);
    CHECK(!client.Ready() && !fixture.loaded && !fixture.logged_in);
    if (!sign_in)
    {
        CHECK(false);
        return;
    }
    sign_in(std::move(login));
    client.Idle();
    CHECK(client.Ready() && fixture.loaded && fixture.logged_in && fixture.errors == 0);
    client.Logout();
    CHECK(!client.Ready());
}

void CheckAsync()
{
    Complete pending;
    int errors = 0;
    {
        Client client(
            {}, [&](const Request&, Complete done) { pending = std::move(done); },
            [&](Event event, std::string_view)
            {
                CHECK(event == Event::Error);
                ++errors;
            });
        client.LoadGame("invalid");
        CHECK(!pending && errors == 1);
        client.Login("Fixture", std::string(1, 'x'));
        CHECK(pending && !client.Ready());
        pending({});
        pending({});
        CHECK(errors == 2);
        client.Login("Fixture", std::string(1, 'x'));
    }
    pending({});
    CHECK(errors == 2);
}

void CheckHardcoreSession()
{
    Fixture fixture;
    Client client([&](std::uint32_t address, std::span<std::uint8_t> bytes)
                  { return fixture.Read(address, bytes); },
                  [&](const Request& request, const Complete& done)
                  {
                      if (request.post_data.starts_with("r=startsession&"))
                      {
                          CHECK(request.post_data.contains("&h=1&"));
                          done({kHttpOk, kSession});
                          return;
                      }
                      if (request.post_data.starts_with("r=awardachievement&"))
                      {
                          CHECK(request.post_data.contains("&h=1&"));
                          ++fixture.awards;
                          done({kHttpOk, kAward});
                          return;
                      }
                      done(fixture.Respond(request));
                  },
                  [&](Event event, std::string_view text) { fixture.Notify(event, text); });
    client.SetHardcore(true);
    CHECK(client.CurrentState() == achievements::State::Offline && client.Hardcore());
    client.Login("Fixture", std::string(1, 'x'));
    CHECK(client.CurrentState() == achievements::State::Ready);
    client.LoadGame(kHash);
    client.Idle();
    CHECK(client.CurrentState() == achievements::State::Active && client.Ready());
    client.Frame();
    // Save-state progress serialization is blocked in hardcore mode.
    CHECK(client.SaveProgress().empty());
    constexpr std::array<std::uint8_t, 4> kDummy{1, 2, 3, 4};
    CHECK(!client.RestoreProgress(kDummy));
    fixture.value = 1;
    client.Frame();
    client.Frame();
    CHECK(fixture.awards == 1 && fixture.notifications == 1);
    client.SetEnabled(false);
    CHECK(client.CurrentState() == achievements::State::Disabled && !client.Ready());
}
} // namespace

int main()
{
    CheckSession();
    CheckHardcoreSession();
    CheckUnmappedMemory();
    CheckDeferredLogin();
    CheckAsync();
    return s_failures == 0 ? 0 : 1;
}
