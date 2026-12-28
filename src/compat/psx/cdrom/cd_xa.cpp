#include "compat/psx/cdrom/cd_xa.h"

#include "compat/psx/bus/console.h"
#include "compat/psx/cdrom/xa_decoder.h"
#include "compat/psx/psyq/_backend.h"
#include "compat/psx/spu/audio.h"

#include <cstddef>
#include <cstdint>
#include <span>

namespace psx
{

void XaReset()
{
    psx::DrainSPUWorker();
    ActiveConsole()->xa.Reset();
}

void XaPlay(const std::uint8_t* raw_sector, std::span<const std::uint8_t> pcm)
{
    psx::DrainSPUWorker();
    ActiveConsole()->xa.DecodeSector(raw_sector, pcm);
}

void XaSetVolume(const XaVolume& volume)
{
    psx::DrainSPUWorker();
    ActiveConsole()->xa.SetVolume(volume);
}

void XaSetMute(bool mute)
{
    psx::DrainSPUWorker();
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
