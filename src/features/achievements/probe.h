#pragma once

#include "features/achievements/client.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace core::memory
{
class IMemoryView;
} // namespace core::memory

namespace psx
{
class IDiscSource;
} // namespace psx

namespace runtime
{
using AreaReader = std::uint16_t (*)();
using SyncHTTPPost = std::function<Response(const Request&)>;

enum class RestrictedFeature : std::uint8_t
{
    Cheats,
    Rewind,
    SaveStateLoad,
    DevRoom,
    Mods,
    SpeedAssist,
};

enum class ToastKind : std::uint8_t
{
    Info,
    Success,
    Error,
};

struct ToastMessage
{
    ToastKind kind = ToastKind::Info;
    std::string text;
};

struct Credentials
{
    std::string username;
    std::string token;
};

struct ProbeConfig
{
    bool enabled = false;
    bool hardcore = false;
    bool notifications = true;
    std::string username{};
    std::filesystem::path credentials_path{};
};

[[nodiscard]] bool HardcoreBlocksFeature(bool hardcore_active, RestrictedFeature feature) noexcept;

[[nodiscard]] std::optional<Credentials> LoadCredentials(const std::filesystem::path& path);
[[nodiscard]] bool SaveCredentials(const std::filesystem::path& path, const Credentials& creds,
                                   std::string* error_out = nullptr);
bool ClearCredentials(const std::filesystem::path& path);

[[nodiscard]] std::string DiscHash(psx::IDiscSource& disc);
[[nodiscard]] std::size_t ReadArea(AreaReader read, std::uint32_t address,
                                   std::span<std::uint8_t> bytes);
// Reads from the full 2 MiB PS1 main RAM address space (physical 0x000000..0x1FFFFF,
// KSEG0 0x80000000..0x801FFFFF, or KSEG1 0xA0000000..0xA01FFFFF).
// Rejects empty, unmapped, and cross-boundary reads by returning 0.
[[nodiscard]] std::size_t ReadPsxRam(const core::memory::IMemoryView* arenas,
                                     std::span<const std::uint8_t> main_ram, std::uint32_t address,
                                     std::span<std::uint8_t> bytes) noexcept;
void SetLiveMemoryView(const core::memory::IMemoryView* view) noexcept;
[[nodiscard]] std::size_t ReadLivePsxRam(std::uint32_t address,
                                         std::span<std::uint8_t> bytes) noexcept;

class Probe
{
public:
    Probe();
    ~Probe();
    Probe(const Probe&) = delete;
    Probe& operator=(const Probe&) = delete;
    Probe(Probe&&) = delete;
    Probe& operator=(Probe&&) = delete;

    void Configure(const ProbeConfig& config);
    void SetHTTPPost(SyncHTTPPost post);
    void Start(psx::IDiscSource& disc, AreaReader read = nullptr);
    void Login(const std::string& username, const std::string& token, bool persist = false);
    void Logout(bool clear_saved = true);
    // Dispatches completed async HTTP responses on the simulation thread.
    void Poll();
    void Frame();

    [[nodiscard]] Transport MakeAsyncTransport();
    [[nodiscard]] State CurrentState() const noexcept;
    [[nodiscard]] bool IsHardcoreActive() const noexcept;

    [[nodiscard]] bool Hardcore() const noexcept { return IsHardcoreActive(); }

    [[nodiscard]] bool HardcoreBlocksFeature(RestrictedFeature feature) const noexcept;
    [[nodiscard]] std::string StatusSummary() const;
    [[nodiscard]] std::string DiscHashValue() const;
    [[nodiscard]] std::string GameTitle() const;
    [[nodiscard]] std::string Username() const;
    [[nodiscard]] std::vector<ToastMessage> TakePendingToasts();
    [[nodiscard]] std::size_t PendingRequestCount() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace achievements
