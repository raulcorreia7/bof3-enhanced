#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace core::memory
{
class Arena;
}

namespace runtime
{

[[nodiscard]] bool XorRleEncode(std::span<const std::uint8_t> base,
                                std::span<const std::uint8_t> target,
                                std::vector<std::uint8_t>& out_delta);

[[nodiscard]] bool XorRleDecode(std::span<const std::uint8_t> base,
                                std::span<const std::uint8_t> delta,
                                std::vector<std::uint8_t>& out_target);

[[nodiscard]] bool XorRleApplyInPlace(std::span<std::uint8_t> state,
                                      std::span<const std::uint8_t> delta);

class Lz4DeltaCodec
{
public:
    Lz4DeltaCodec() = default;

    void ReleaseState();
    [[nodiscard]] std::size_t StateBytes() const noexcept;

    [[nodiscard]] bool Encode(std::span<const std::uint8_t> base,
                              std::span<const std::uint8_t> target,
                              std::vector<std::uint8_t>& out_delta);

    [[nodiscard]] bool Encode(std::span<const std::uint8_t> base,
                              std::span<const std::uint8_t> target,
                              std::vector<std::uint8_t>& out_delta, core::memory::Arena& scratch);

    [[nodiscard]] bool Compress(std::span<const std::uint8_t> raw,
                                std::vector<std::uint8_t>& out_compressed);

    [[nodiscard]] bool Compress(std::span<const std::uint8_t> raw,
                                std::vector<std::uint8_t>& out_compressed,
                                core::memory::Arena& scratch);

    static constexpr std::size_t kDefaultMaxDecompressedBytes = 64UZ * 1024UZ * 1024UZ;

    [[nodiscard]] static bool
    Decompress(std::span<const std::uint8_t> compressed, std::vector<std::uint8_t>& out_raw,
               std::size_t max_output_bytes = kDefaultMaxDecompressedBytes);

    [[nodiscard]] static bool ApplyInPlace(std::span<std::uint8_t> state,
                                           std::span<const std::uint8_t> delta);

    [[nodiscard]] static bool Decode(std::span<const std::uint8_t> base,
                                     std::span<const std::uint8_t> delta,
                                     std::vector<std::uint8_t>& out_target);

private:
    void EnsureState();
    std::vector<std::uint64_t> m_lz4_state;
};

} // namespace runtime
