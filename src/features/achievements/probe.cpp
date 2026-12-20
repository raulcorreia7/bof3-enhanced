#include "features/achievements/probe.h"

#include "console/cdrom/disc.h"

#include "base/log.h"
#include "base/os.h"
#include "features/achievements/client.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <rc_consoles.h>
#include <rc_hash.h>
#include <span>
#include <string>
#include <string_view>

namespace achievements
{
namespace
{
// SLUS-00422 g_GameArea.area_id from the retail symbol table, relative to PS1 RAM.
constexpr std::uint32_t kAreaOffset = 1326848U;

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
}

std::string DiscHash(psx::IDiscSource& disc)
{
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

void Probe::Start(psx::IDiscSource& disc, AreaReader read)
{
    const char* enabled = core::GetEnv("ACHIEVEMENTS_RA_PROBE");
    if (!read || !enabled || std::string_view(enabled) != "1")
    {
        return;
    }
    const auto hash = DiscHash(disc);
    if (hash.empty())
    {
        core::Log::Warn("achievements", "Cannot identify this disc. Offline probe disabled.");
        return;
    }
    m_read = read;
    m_client = std::make_unique<Client>([read](std::uint32_t address, std::span<std::uint8_t> bytes)
                                        { return ReadArea(read, address, bytes); },
                                        [](const Request&, const Complete& complete)
                                        { complete({}); }, [](Event, std::string_view) {});
    core::Log::Info("achievements", "Offline casual probe for {}. Submissions disabled.", hash);
}

void Probe::Frame()
{
    if (!m_client)
    {
        return;
    }
    const auto area = m_read();
    if (area != m_area)
    {
        core::Log::Info("achievements", "Observed area {}", area);
        m_area = area;
    }
    m_client->Frame();
}

bool Probe::Hardcore() const noexcept
{
    return m_client != nullptr && m_client->Hardcore();
}
}
