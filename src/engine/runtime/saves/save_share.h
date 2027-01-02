#pragma once
#include <array>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace runtime
{
enum class SaveShareKind : std::uint8_t
{
    Card = 1,
    Slot = 2,
    State = 3,
    Bundle = 4
};

struct DecodedSaveShare
{
    SaveShareKind kind;
    std::vector<std::uint8_t> bytes;
};

inline constexpr std::size_t kMaxShareBytes = 1024UZ * 1024UZ + 1024UZ;
inline constexpr std::size_t kMaxShareText = 2UZ * 1024UZ * 1024UZ;
inline constexpr std::string_view kDefaultPasteEndpoint = "https://paste.rs/";
using ShareText = std::expected<std::string, std::string>;
using ShareData = std::expected<DecodedSaveShare, std::string>;
inline constexpr std::size_t kMaxShareCards = 8;
using SaveParts = std::array<std::span<const std::uint8_t>, kMaxShareCards>;
// Views borrow the payload. Bundled cards occupy their wire indices, other saves use index 0.
[[nodiscard]] std::optional<SaveParts> SplitSavePayload(SaveShareKind kind,
                                                        std::span<const std::uint8_t> bytes);
[[nodiscard]] ShareText EncodeCardBundle(std::span<const std::vector<std::uint8_t>> cards);
[[nodiscard]] ShareText EncodeSaveString(SaveShareKind kind, std::span<const std::uint8_t> bytes);
[[nodiscard]] ShareData DecodeSaveString(std::string_view input);
[[nodiscard]] ShareText NormalizePasteUrl(std::string_view url);
[[nodiscard]] ShareText UploadSavePaste(std::string_view text,
                                        std::string_view endpoint = kDefaultPasteEndpoint);
[[nodiscard]] ShareData ReadSavePaste(std::string_view input);
}
