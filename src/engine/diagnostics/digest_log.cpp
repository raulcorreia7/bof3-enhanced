#include "engine/diagnostics/digest_log.h"

#include "compat/psx/bus/arena.h"
#include "compat/psx/bus/console.h"
#include "compat/psx/gpu/video.h"
#include "compat/psx/spu/spu.h"
#include "engine/core/fs/fs.h"
#include "engine/core/log/log.h"
#include "engine/platform/video/video.h"

#include <array>
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <format>
#include <span>
#include <string>
#include <system_error>

namespace runtime
{

std::string FormatDigestLine(const VBlankDigests& digests)
{
    return std::format("{}\t{:016x}\t{:016x}\t{:016x}\t{:016x}\t{:016x}\n", digests.vblank,
                       digests.ram, digests.scratchpad, digests.vram, digests.spu_ram,
                       digests.audio_pcm);
}

DigestLogger::~DigestLogger()
{
    Close();
}

bool DigestLogger::Open(const std::filesystem::path& file)
{
    Close();
    if (const auto parent = file.parent_path(); !parent.empty())
    {
        std::error_code ec;
        std::filesystem::create_directories(parent, ec);
    }
    m_log = core::fs::OpenFile(file, "w");
    if (!m_log)
    {
        core::Log::Error("digest", "cannot write the digest log \"{}\"", file.string());
        return false;
    }
    std::fputs("vblank\tram\tscratchpad\tvram\tspu_ram\taudio_pcm\tdisplay\n", m_log.get());
    m_vram_buf.resize(psx::kCanonicalVRAMBytes);
    return true;
}

void DigestLogger::RecordVBlank(std::uint64_t vblank, std::span<const std::int16_t> audio_pcm)
{
    if (!m_log)
    {
        return;
    }
    const std::span<const std::uint8_t> ram = psx::ActiveArenaRamSpan();
    std::array<std::uint8_t, psx::kArenaScratchpadBytes> sp_buf{};
    const std::span<const std::uint8_t> scratchpad = psx::CanonicalizeActiveScratchpad(sp_buf)
                                                         ? std::span<const std::uint8_t>(sp_buf)
                                                         : std::span<const std::uint8_t>{};
    const bool vram_ok = platform::gfx::ReadCanonicalVRAM16(m_vram_buf);
    const std::span<const std::uint8_t> vram =
        vram_ok ? std::span<const std::uint8_t>(m_vram_buf) : std::span<const std::uint8_t>{};
    const std::span<const std::uint8_t> spu_ram(psx::GlobalSPU().Ram(), psx::kSPURamSize);

    const VBlankDigests digests =
        ComputeVBlankDigests(vblank, ram, scratchpad, vram, spu_ram, audio_pcm);

    std::fprintf(m_log.get(),
                 "%" PRIu64 "\t%016" PRIx64 "\t%016" PRIx64 "\t%016" PRIx64 "\t%016" PRIx64
                 "\t%016" PRIx64 "\t%d\n",
                 digests.vblank, digests.ram, digests.scratchpad, digests.vram, digests.spu_ram,
                 digests.audio_pcm, platform::gfx::GetVideoStats().display_on ? 1 : 0);
}

void DigestLogger::Close()
{
    m_vram_buf.clear();
    if (m_log)
    {
        std::fflush(m_log.get());
        m_log.reset();
    }
}

} // namespace runtime
