#include "engine/achievements/probe.h"

#ifdef ENHANCED_RETROACHIEVEMENTS
  #include "compat/psx/cdrom/disc.h"
#endif

#include "engine/achievements/client.h"
#include "engine/core/fs/fs.h"
#include "engine/core/log/log.h"
#include "engine/platform/os/os.h"

#ifdef ENHANCED_RETROACHIEVEMENTS
  #include <rc_consoles.h>
  #include <rc_hash.h>
#endif

#include "engine/core/memory/memory_view.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <filesystem>
#include <format>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace runtime
{
namespace
{
// SLUS-00422 g_GameArea.area_id from the retail symbol table, relative to PS1 RAM.
constexpr std::uint32_t kAreaOffset = 1326848U;
constexpr std::uint32_t kPsxRamBase = 0x80000000U;
constexpr std::uint32_t kPsxRamSize = 0x00200000U;
constexpr std::uint32_t kKseg1RamBase = 0xA0000000U;
constexpr std::size_t kMaxCredFileBytes = 4096U;
constexpr std::string_view kCredHeader = "bof3-ra-cred-v1\n";

std::atomic<const core::memory::IMemoryView*> s_live_memory_view{nullptr};

bool ResolveRamOffset(std::uint32_t address, std::uint32_t& out_offset) noexcept
{
    if (address < kPsxRamSize)
    {
        out_offset = address;
        return true;
    }
    if (address >= kPsxRamBase && address - kPsxRamBase < kPsxRamSize)
    {
        out_offset = address - kPsxRamBase;
        return true;
    }
    if (address >= kKseg1RamBase && address - kKseg1RamBase < kPsxRamSize)
    {
        out_offset = address - kKseg1RamBase;
        return true;
    }
    return false;
}

bool ValidCredentialField(std::string_view value) noexcept
{
    constexpr std::string_view kForbidden("\r\n\0", 3U);
    return !value.empty() && value.find_first_of(kForbidden) == std::string_view::npos;
}

std::string_view TrimLine(std::string_view line) noexcept
{
    if (!line.empty() && line.back() == '\r')
    {
        line.remove_suffix(1U);
    }
    return line;
}

struct AsyncJob
{
    Request request;
    Complete complete;
};

struct CompletedJob
{
    Complete complete;
    Response response;
};

class AsyncDispatcher
{
public:
    AsyncDispatcher() = default;

    ~AsyncDispatcher() { Stop(); }

    AsyncDispatcher(const AsyncDispatcher&) = delete;
    AsyncDispatcher& operator=(const AsyncDispatcher&) = delete;
    AsyncDispatcher(AsyncDispatcher&&) = delete;
    AsyncDispatcher& operator=(AsyncDispatcher&&) = delete;

    void SetPost(SyncHTTPPost post)
    {
        std::scoped_lock lock(m_mutex);
        m_post = std::move(post);
    }

    void Enqueue(Request request, Complete complete)
    {
        if (!complete)
        {
            return;
        }
        bool has_worker = false;
        {
            std::scoped_lock lock(m_mutex);
            if (m_closed)
            {
                return;
            }
            if (!m_post)
            {
                m_completed.push_back({std::move(complete), {}});
                m_has_completed.store(true, std::memory_order_release);
                m_pending.fetch_add(1U, std::memory_order_relaxed);
                return;
            }
            if (!m_worker_started)
            {
                m_stopping = false;
                m_worker_started = true;
                m_worker = std::thread([this]() { WorkerLoop(); });
            }
            m_queue.push_back({std::move(request), std::move(complete)});
            m_pending.fetch_add(1U, std::memory_order_relaxed);
            has_worker = true;
        }
        if (has_worker)
        {
            m_cv.notify_one();
        }
    }

    void Drain()
    {
        if (!m_has_completed.load(std::memory_order_acquire))
        {
            return;
        }
        std::vector<CompletedJob> ready;
        {
            std::scoped_lock lock(m_mutex);
            ready.swap(m_completed);
            m_has_completed.store(false, std::memory_order_release);
        }
        for (auto& item : ready)
        {
            m_pending.fetch_sub(1U, std::memory_order_relaxed);
            if (item.complete)
            {
                item.complete(std::move(item.response));
            }
        }
    }

    [[nodiscard]] std::size_t PendingCount() const noexcept
    {
        return m_pending.load(std::memory_order_relaxed);
    }

    void Stop(bool permanent = false)
    {
        std::thread worker;
        std::deque<AsyncJob> dropped_queue;
        std::vector<CompletedJob> dropped_completed;
        {
            std::scoped_lock lock(m_mutex);
            m_stopping = true;
            if (permanent)
            {
                m_closed = true;
            }
            worker = std::move(m_worker);
            m_worker_started = false;
            dropped_queue.swap(m_queue);
            dropped_completed.swap(m_completed);
            m_has_completed.store(false, std::memory_order_release);
            m_pending.store(0U, std::memory_order_relaxed);
        }
        m_cv.notify_all();
        if (worker.joinable())
        {
            if (worker.get_id() == std::this_thread::get_id())
            {
                worker.detach();
            }
            else
            {
                worker.join();
            }
        }
    }

private:
    void WorkerLoop()
    {
        for (;;)
        {
            AsyncJob job;
            SyncHTTPPost post;
            {
                std::unique_lock lock(m_mutex);
                m_cv.wait(lock, [this]() { return m_stopping || !m_queue.empty(); });
                if (m_stopping)
                {
                    return;
                }
                job = std::move(m_queue.front());
                m_queue.pop_front();
                post = m_post;
            }
            Response response{};
            if (post)
            {
                response = post(job.request);
            }
            {
                std::scoped_lock lock(m_mutex);
                if (!m_stopping)
                {
                    m_completed.push_back({std::move(job.complete), std::move(response)});
                    m_has_completed.store(true, std::memory_order_release);
                }
            }
        }
    }

    mutable std::mutex m_mutex;
    std::condition_variable m_cv;
    std::deque<AsyncJob> m_queue;
    std::vector<CompletedJob> m_completed;
    SyncHTTPPost m_post;
    std::thread m_worker;
    bool m_worker_started = false;
    bool m_stopping = false;
    bool m_closed = false;
    std::atomic<bool> m_has_completed{false};
    std::atomic<std::size_t> m_pending{0U};
};

#ifdef ENHANCED_RETROACHIEVEMENTS
std::size_t ReadSector(void* source, std::uint32_t sector, void* output, std::size_t count)
{
    auto& disc = *static_cast<psx::IDiscSource*>(source);
    std::array<std::uint8_t, psx::kRawSectorSize> scratch{};
    const auto view = disc.SectorView(sector, scratch);
    if (view.size() < psx::kSectorDataOffset + psx::kSectorSize)
    {
        return 0;
    }
    const auto size = std::min<std::size_t>(psx::kSectorSize, count);
    std::copy_n(view.data() + psx::kSectorDataOffset, size, static_cast<std::uint8_t*>(output));
    return size;
}
#endif
} // namespace

bool CanTransition(State from, State to) noexcept
{
    switch (from)
    {
    case State::Disabled:
        return to == State::Disabled || to == State::Offline || to == State::Error;
    case State::Offline:
        return to == State::Disabled || to == State::Offline || to == State::LoggingIn ||
               to == State::Error;
    case State::LoggingIn:
        return to == State::Disabled || to == State::Offline || to == State::Ready ||
               to == State::Error;
    case State::Ready:
        return to == State::Disabled || to == State::Offline || to == State::LoggingIn ||
               to == State::Active || to == State::Error;
    case State::Active:
        return to == State::Disabled || to == State::Offline || to == State::Ready ||
               to == State::Error;
    case State::Error:
        return to == State::Disabled || to == State::Offline || to == State::LoggingIn;
    }
    return false;
}

std::string_view StateName(State state) noexcept
{
    switch (state)
    {
    case State::Disabled:
        return "Disabled";
    case State::Offline:
        return "Offline";
    case State::LoggingIn:
        return "LoggingIn";
    case State::Ready:
        return "Ready";
    case State::Active:
        return "Active";
    case State::Error:
        return "Error";
    }
    return "Offline";
}

bool HardcoreBlocksFeature(bool hardcore_active, RestrictedFeature feature) noexcept
{
    if (!hardcore_active)
    {
        return false;
    }
    switch (feature)
    {
    case RestrictedFeature::Cheats:
    case RestrictedFeature::Rewind:
    case RestrictedFeature::SaveStateLoad:
    case RestrictedFeature::DevRoom:
    case RestrictedFeature::Mods:
    case RestrictedFeature::SpeedAssist:
        return true;
    }
    return false;
}

std::optional<Credentials> LoadCredentials(const std::filesystem::path& path)
{
    if (path.empty())
    {
        return std::nullopt;
    }
    const auto bytes = core::fs::ReadFileBytes(path, nullptr, kMaxCredFileBytes);
    if (!bytes || bytes->empty())
    {
        return std::nullopt;
    }
    std::string_view text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    if (!text.starts_with(kCredHeader))
    {
        return std::nullopt;
    }
    text.remove_prefix(kCredHeader.size());
    const std::size_t nl = text.find('\n');
    if (nl == std::string_view::npos)
    {
        return std::nullopt;
    }
    const std::string_view user = TrimLine(text.substr(0U, nl));
    text.remove_prefix(nl + 1U);
    const std::size_t end_nl = text.find('\n');
    const std::string_view token =
        TrimLine(end_nl == std::string_view::npos ? text : text.substr(0U, end_nl));
    if (!ValidCredentialField(user) || !ValidCredentialField(token))
    {
        return std::nullopt;
    }
    return Credentials{.username = std::string(user), .token = std::string(token)};
}

bool SaveCredentials(const std::filesystem::path& path, const Credentials& creds,
                     std::string* error_out)
{
    if (path.empty() || !ValidCredentialField(creds.username) || !ValidCredentialField(creds.token))
    {
        if (error_out != nullptr)
        {
            *error_out = "Invalid RetroAchievements credential fields";
        }
        return false;
    }
    std::string payload;
    payload.reserve(kCredHeader.size() + creds.username.size() + creds.token.size() + 2U);
    payload.append(kCredHeader);
    payload.append(creds.username);
    payload.push_back('\n');
    payload.append(creds.token);
    payload.push_back('\n');
    const std::span<const std::uint8_t> data(reinterpret_cast<const std::uint8_t*>(payload.data()),
                                             payload.size());
    return core::fs::WriteFilePrivateAtomic(path, data, error_out);
}

bool ClearCredentials(const std::filesystem::path& path)
{
    if (path.empty())
    {
        return false;
    }
    std::error_code ec;
    const bool removed = std::filesystem::remove(path, ec);
    return !ec && removed;
}

std::string DiscHash(psx::IDiscSource& disc)
{
#ifdef ENHANCED_RETROACHIEVEMENTS
    rc_hash_iterator_t iterator{};
    rc_hash_initialize_iterator(&iterator, "disc.cue", nullptr, 0);
    iterator.userdata = &disc;
    auto& reader = iterator.callbacks.cdreader;
    reader.open_track_iterator = [](const char*, std::uint32_t track, const rc_hash_iterator_t* it)
    { return track == 1U ? it->userdata : nullptr; };
    reader.first_track_sector = [](void*) { return 0U; };
    reader.read_sector = ReadSector;
    reader.close_track = [](void*) {};
    constexpr std::size_t kHashBytes = 33U;
    std::array<char, kHashBytes> hash{};
    const bool success = rc_hash_generate(hash.data(), RC_CONSOLE_PLAYSTATION, &iterator) != 0;
    rc_hash_destroy_iterator(&iterator);
    return success ? hash.data() : std::string{};
#else
    (void)disc;
    return {};
#endif
}

std::size_t ReadArea(AreaReader read, std::uint32_t address, std::span<std::uint8_t> bytes)
{
    if (!read || bytes.empty() || address < kAreaOffset || address - kAreaOffset >= 2U ||
        bytes.size() > 2U - (address - kAreaOffset))
    {
        return 0;
    }
    const auto value = read();
    constexpr unsigned kByteBits = 8U;
    const std::array data{static_cast<std::uint8_t>(value),
                          static_cast<std::uint8_t>(value >> kByteBits)};
    std::copy_n(data.data() + (address - kAreaOffset), bytes.size(), bytes.data());
    return bytes.size();
}

std::size_t ReadPsxRam(const core::memory::IMemoryView* arenas,
                       std::span<const std::uint8_t> main_ram, std::uint32_t address,
                       std::span<std::uint8_t> bytes) noexcept
{
    std::uint32_t offset = 0U;
    if (bytes.empty() || !ResolveRamOffset(address, offset) || bytes.size() > kPsxRamSize - offset)
    {
        return 0U;
    }
    if (arenas == nullptr)
    {
        if (offset > main_ram.size() || bytes.size() > main_ram.size() - offset)
        {
            return 0U;
        }
        std::memcpy(bytes.data(), main_ram.data() + offset, bytes.size());
        return bytes.size();
    }
    std::size_t done = arenas->Read(kPsxRamBase + offset, bytes);
    while (done < bytes.size())
    {
        const std::uint32_t cur_off = offset + static_cast<std::uint32_t>(done);
        const std::size_t chunk = arenas->Read(kPsxRamBase + cur_off, bytes.subspan(done));
        if (chunk > 0U)
        {
            done += chunk;
            continue;
        }
        if (cur_off >= main_ram.size())
        {
            return 0U;
        }
        bytes[done++] = main_ram[cur_off];
    }
    return bytes.size();
}

void SetLiveMemoryView(const core::memory::IMemoryView* view) noexcept
{
    s_live_memory_view.store(view, std::memory_order_release);
}

std::size_t ReadLivePsxRam(std::uint32_t address, std::span<std::uint8_t> bytes) noexcept
{
    std::uint32_t offset = 0U;
    if (bytes.empty() || !ResolveRamOffset(address, offset) || bytes.size() > kPsxRamSize - offset)
    {
        return 0U;
    }
    const core::memory::IMemoryView* view = s_live_memory_view.load(std::memory_order_acquire);
    if (view == nullptr)
    {
        return 0U;
    }
    return view->Read(kPsxRamBase + offset, bytes);
}

struct Probe::Impl
{
    ProbeConfig config{};
    AreaReader area_reader = nullptr;
    std::optional<std::uint16_t> last_area;
    std::string disc_hash;
    State fallback_state = State::Disabled;
    AsyncDispatcher dispatcher;
    std::vector<ToastMessage> toasts;
#ifdef ENHANCED_RETROACHIEVEMENTS
    std::unique_ptr<Client> client;
#endif

    void PushToast(ToastKind kind, std::string text)
    {
        if (text.empty())
        {
            return;
        }
        if (!config.notifications && kind != ToastKind::Error)
        {
            return;
        }
        toasts.push_back({kind, std::move(text)});
    }

    void HandleEvent(Event event, std::string_view text)
    {
        switch (event)
        {
        case Event::LoggedIn:
            PushToast(ToastKind::Success,
                      text.empty() ? "RetroAchievements: Signed in"
                                   : std::format("RetroAchievements: Signed in as {}", text));
            break;
        case Event::LoggedOut:
            PushToast(ToastKind::Info, "RetroAchievements: Signed out");
            break;
        case Event::GameLoaded:
            PushToast(ToastKind::Info, text.empty()
                                           ? "RetroAchievements: Game loaded"
                                           : std::format("RetroAchievements: {} ({})", text,
                                                         config.hardcore ? "Hardcore" : "Casual"));
            break;
        case Event::AchievementUnlocked:
            PushToast(ToastKind::Success, text.empty()
                                              ? "Achievement Unlocked"
                                              : std::format("Achievement Unlocked: {}", text));
            break;
        case Event::Error:
            PushToast(ToastKind::Error, text.empty() ? "RetroAchievements error"
                                                     : std::format("RetroAchievements: {}", text));
            break;
        }
    }

    [[nodiscard]] std::size_t ReadMemory(std::uint32_t address,
                                         std::span<std::uint8_t> bytes) const noexcept
    {
        if (area_reader != nullptr && address >= kAreaOffset && address - kAreaOffset < 2U &&
            bytes.size() <= 2U - (address - kAreaOffset))
        {
            return ReadArea(area_reader, address, bytes);
        }
        return ReadLivePsxRam(address, bytes);
    }

#ifdef ENHANCED_RETROACHIEVEMENTS
    void StartClient(bool probe_mode, Probe& owner)
    {
        if (!client)
        {
            client = std::make_unique<Client>(
                [this](std::uint32_t address, std::span<std::uint8_t> bytes)
                { return ReadMemory(address, bytes); }, owner.MakeAsyncTransport(),
                [this](Event event, std::string_view text) { HandleEvent(event, text); });
        }
        if (probe_mode && !config.enabled)
        {
            client->SetEnabled(true);
            client->SetHardcore(false);
            core::Log::Info("achievements", "Offline casual probe for {}. Submissions disabled.",
                            disc_hash);
            return;
        }
        client->SetEnabled(true);
        client->SetHardcore(config.hardcore);
        if (const auto creds = LoadCredentials(config.credentials_path))
        {
            client->Login(creds->username, creds->token);
            client->LoadGame(disc_hash);
        }
        else
        {
            core::Log::Info("achievements", "No saved RetroAchievements credentials found.");
        }
    }
#endif
};

Probe::Probe() : m_impl(std::make_unique<Impl>()) {}

Probe::~Probe()
{
    if (m_impl)
    {
        m_impl->dispatcher.Stop(true);
#ifdef ENHANCED_RETROACHIEVEMENTS
        m_impl->client.reset();
#endif
    }
}

void Probe::Configure(const ProbeConfig& config)
{
    m_impl->config = config;
#ifdef ENHANCED_RETROACHIEVEMENTS
    if (m_impl->client)
    {
        m_impl->client->SetEnabled(config.enabled);
        m_impl->client->SetHardcore(config.enabled && config.hardcore);
    }
#else
    if (!config.enabled)
    {
        m_impl->fallback_state = State::Disabled;
    }
    else if (m_impl->fallback_state == State::Disabled)
    {
        m_impl->fallback_state = State::Offline;
    }
#endif
}

void Probe::SetHTTPPost(SyncHTTPPost post)
{
    m_impl->dispatcher.SetPost(std::move(post));
}

Transport Probe::MakeAsyncTransport()
{
    return [this](Request request, Complete complete)
    { m_impl->dispatcher.Enqueue(std::move(request), std::move(complete)); };
}

void Probe::Start(psx::IDiscSource& disc, AreaReader read)
{
    m_impl->area_reader = read;
    const char* probe_env = core::os::GetEnv("ACHIEVEMENTS_RA_PROBE");
    const bool probe_mode = probe_env != nullptr && std::string_view(probe_env) == "1";
    if (!m_impl->config.enabled && !probe_mode)
    {
        m_impl->fallback_state = State::Disabled;
        return;
    }

    m_impl->disc_hash = DiscHash(disc);
#ifdef ENHANCED_RETROACHIEVEMENTS
    if (m_impl->disc_hash.empty())
    {
        core::Log::Warn("achievements", "Cannot identify this disc. RetroAchievements disabled.");
        m_impl->fallback_state = State::Error;
        m_impl->PushToast(ToastKind::Error, "RetroAchievements: Unrecognized disc image");
        return;
    }
    m_impl->StartClient(probe_mode, *this);
#else
    if (probe_mode || m_impl->config.enabled)
    {
        m_impl->fallback_state = State::Offline;
        core::Log::Info("achievements",
                        "RetroAchievements disabled at build time (BOF3_RETROACHIEVEMENTS=OFF).");
    }
#endif
}

void Probe::Login(const std::string& username, const std::string& token, bool persist)
{
    if (!ValidCredentialField(username) || !ValidCredentialField(token))
    {
        m_impl->HandleEvent(Event::Error, "Missing or invalid sign-in details");
        return;
    }
    if (persist && !m_impl->config.credentials_path.empty())
    {
        std::string err;
        if (!SaveCredentials(m_impl->config.credentials_path, {username, token}, &err))
        {
            core::Log::Warn("achievements", "Could not save credentials: {}", err);
        }
    }
    m_impl->config.username = username;
#ifdef ENHANCED_RETROACHIEVEMENTS
    if (m_impl->client)
    {
        m_impl->client->Login(username, token);
        if (!m_impl->disc_hash.empty())
        {
            m_impl->client->LoadGame(m_impl->disc_hash);
        }
    }
#else
    m_impl->HandleEvent(Event::Error, "Built without rcheevos support");
#endif
}

void Probe::Logout(bool clear_saved)
{
    if (clear_saved && !m_impl->config.credentials_path.empty())
    {
        (void)ClearCredentials(m_impl->config.credentials_path);
    }
    m_impl->config.username.clear();
#ifdef ENHANCED_RETROACHIEVEMENTS
    if (m_impl->client)
    {
        m_impl->client->Logout();
    }
#else
    m_impl->fallback_state = m_impl->config.enabled ? State::Offline : State::Disabled;
#endif
}

void Probe::Poll()
{
    m_impl->dispatcher.Drain();
}

void Probe::Frame()
{
    Poll();
#ifdef ENHANCED_RETROACHIEVEMENTS
    if (!m_impl->client)
    {
        return;
    }
    if (m_impl->area_reader != nullptr)
    {
        const auto area = m_impl->area_reader();
        if (area != m_impl->last_area)
        {
            core::Log::Info("achievements", "Observed area {}", area);
            m_impl->last_area = area;
        }
    }
    m_impl->client->Frame();
#endif
}

State Probe::CurrentState() const noexcept
{
#ifdef ENHANCED_RETROACHIEVEMENTS
    if (m_impl->client)
    {
        return m_impl->client->CurrentState();
    }
#endif
    return m_impl->fallback_state;
}

bool Probe::IsHardcoreActive() const noexcept
{
#ifdef ENHANCED_RETROACHIEVEMENTS
    return m_impl->client != nullptr && m_impl->client->Hardcore();
#else
    (void)m_impl;
    return false;
#endif
}

bool Probe::HardcoreBlocksFeature(RestrictedFeature feature) const noexcept
{
    return ::runtime::HardcoreBlocksFeature(IsHardcoreActive(), feature);
}

std::string Probe::StatusSummary() const
{
    const std::string_view state = StateName(CurrentState());
#ifdef ENHANCED_RETROACHIEVEMENTS
    if (m_impl->client)
    {
        const std::string_view mode = m_impl->client->Hardcore() ? "Hardcore" : "Casual";
        const std::string_view title = m_impl->client->GameTitle();
        const std::string_view user = m_impl->client->Username();
        if (!title.empty() && !user.empty())
        {
            return std::format("{} ({}, {}, {})", state, mode, user, title);
        }
        if (!user.empty())
        {
            return std::format("{} ({}, {})", state, mode, user);
        }
        return std::format("{} ({})", state, mode);
    }
#endif
    if (!m_impl->config.enabled)
    {
        return "Disabled";
    }
#ifdef ENHANCED_RETROACHIEVEMENTS
    return std::string(state);
#else
    return std::format("{} (not compiled in)", state);
#endif
}

std::string Probe::DiscHashValue() const
{
    return m_impl->disc_hash;
}

std::string Probe::GameTitle() const
{
#ifdef ENHANCED_RETROACHIEVEMENTS
    if (m_impl->client)
    {
        return std::string(m_impl->client->GameTitle());
    }
#else
    (void)m_impl;
#endif
    return {};
}

std::string Probe::Username() const
{
#ifdef ENHANCED_RETROACHIEVEMENTS
    if (m_impl->client && !m_impl->client->Username().empty())
    {
        return std::string(m_impl->client->Username());
    }
#endif
    return m_impl->config.username;
}

std::vector<ToastMessage> Probe::TakePendingToasts()
{
    std::vector<ToastMessage> out;
    out.swap(m_impl->toasts);
    return out;
}

std::size_t Probe::PendingRequestCount() const noexcept
{
    return m_impl->dispatcher.PendingCount();
}

} // namespace achievements
