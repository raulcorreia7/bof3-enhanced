#pragma once

#include <cstdint>

namespace engine
{
class PackSet;
enum class OpeningTier : std::uint16_t;

namespace media
{
void InstallOpening(const PackSet& packs, OpeningTier tier, bool buffered);
}
}
