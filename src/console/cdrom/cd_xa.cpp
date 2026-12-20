#include "console/cdrom/cd_xa.h"

#include "console/bus/console.h"
#include "console/cdrom/xa_decoder.h"
#include "console/psyq/_backend.h"

#include <cstddef>
#include <cstdint>
#include <span>

namespace psx
{

void XaReset()
{
    ActiveConsole()->xa.Reset();
}

void XaPlay(const std::uint8_t* raw_sector, std::span<const std::uint8_t> pcm)
{
    ActiveConsole()->xa.DecodeSector(raw_sector, pcm);
}

void XaSetVolume(const XaVolume& volume)
{
    ActiveConsole()->xa.SetVolume(volume);
}

void XaSetMute(bool mute)
{
    ActiveConsole()->xa.SetMute(mute);
}

std::size_t XaPullSamples(std::int16_t* out, std::size_t num_frames)
{
    return ActiveConsole()->xa.PullSamples(out, num_frames);
}

}

// NOLINTBEGIN(readability-identifier-naming)
extern "C" std::size_t PsxBackend_CdPullSamples(short* out, std::size_t num_frames)
{
    return psx::XaPullSamples(out, num_frames);
}

// NOLINTEND(readability-identifier-naming)
