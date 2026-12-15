#pragma once

#include <cstdint>

namespace engine
{
class IAssetSource;
enum class OpeningTier : std::uint16_t;

namespace media
{
void InstallOpening(const IAssetSource& assets, OpeningTier tier, bool buffered);
}
}
