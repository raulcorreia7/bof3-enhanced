#pragma once

#include "engine/core/math/hash.h"
#include "engine/core/memory/raii.h"

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace runtime
{

struct VBlankDigests
{
    std::uint64_t vblank = 0;
    std::uint64_t ram = 0;
    std::uint64_t scratchpad = 0;
    std::uint64_t vram = 0;
    std::uint64_t spu_ram = 0;
    std::uint64_t audio_pcm = 0;
};

[[nodiscard]] inline VBlankDigests
ComputeVBlankDigests(std::uint64_t vblank, std::span<const std::uint8_t> ram,
                     std::span<const std::uint8_t> scratchpad, std::span<const std::uint8_t> vram,
                     std::span<const std::uint8_t> spu_ram,
                     std::span<const std::int16_t> audio_pcm) noexcept
{
    const auto hash_or_zero = [](std::span<const std::uint8_t> data) noexcept -> std::uint64_t
    { return data.empty() ? 0ULL : core::hash::Fnv1a64(data); };
    return VBlankDigests{
        .vblank = vblank,
        .ram = hash_or_zero(ram),
        .scratchpad = hash_or_zero(scratchpad),
        .vram = hash_or_zero(vram),
        .spu_ram = hash_or_zero(spu_ram),
        .audio_pcm = core::hash::Fnv1a64Le16(audio_pcm),
    };
}

[[nodiscard]] std::string FormatDigestLine(const VBlankDigests& digests);

class DigestLogger
{
public:
    DigestLogger() = default;
    ~DigestLogger();

    DigestLogger(const DigestLogger&) = delete;
    DigestLogger& operator=(const DigestLogger&) = delete;

    bool Open(const std::filesystem::path& file);
    void RecordVBlank(std::uint64_t vblank, std::span<const std::int16_t> audio_pcm = {});
    void Close();

    [[nodiscard]] bool IsOpen() const noexcept { return static_cast<bool>(m_log); }

private:
    core::memory::UniqueFile m_log;
    std::vector<std::uint8_t> m_vram_buf;
};

} // namespace runtime
