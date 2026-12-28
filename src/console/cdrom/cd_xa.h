#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace psx
{

struct XaVolume;

void XaReset();
void XaPlay(const std::uint8_t* raw_sector, std::span<const std::uint8_t> pcm = {});
void XaSetVolume(const XaVolume& volume);
void XaSetMute(bool mute);
std::size_t XaPullSamples(std::int16_t* out, std::size_t num_frames);

}
