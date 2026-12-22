#pragma once

#include <cstdint>

namespace runtime
{
class IAssetSource;
enum class OpeningTier : std::uint16_t;
} // namespace runtime

namespace platform::media
{
void InstallOpening(const runtime::IAssetSource& assets, runtime::OpeningTier tier, bool buffered);
} // namespace platform::media
