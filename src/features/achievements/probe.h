#pragma once

#include <cstdint>
#ifdef ENHANCED_RETROACHIEVEMENTS
  #include "features/achievements/client.h"

  #include <memory>
  #include <optional>
  #include <span>
  #include <string>
#endif

namespace psx
{
class IDiscSource;
}

namespace achievements
{
using AreaReader = std::uint16_t (*)();
#ifdef ENHANCED_RETROACHIEVEMENTS
[[nodiscard]] std::string DiscHash(psx::IDiscSource& disc);
[[nodiscard]] std::size_t ReadArea(AreaReader read, std::uint32_t address,
                                   std::span<std::uint8_t> bytes);

class Probe
{
public:
    void Start(psx::IDiscSource& disc, AreaReader read);
    void Frame();
    [[nodiscard]] bool Hardcore() const noexcept;

private:
    AreaReader m_read = nullptr;
    std::optional<std::uint16_t> m_area;
    std::unique_ptr<Client> m_client;
};
#else
struct Probe
{
    void Start(psx::IDiscSource& /*disc*/, AreaReader /*read*/) const {}

    void Frame() const {}

    // NOLINTNEXTLINE(readability-convert-member-functions-to-static)
    [[nodiscard]] bool Hardcore() const noexcept { return false; }
};
#endif
}
