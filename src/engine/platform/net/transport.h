#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace platform::net
{

inline constexpr std::size_t kDefaultMaxTransferBytes = 16UZ * 1024UZ * 1024UZ;

enum class TransportScheme : std::uint8_t
{
    Unknown,
    Https,
    HTTP,
    Sftp,
    File,
};

enum class TransferPolicy : std::uint8_t
{
    /// Release assets, API metadata, and catalogs from the official release allowlist.
    ReleaseOnly,
    /// User-configured sources: HTTPS, loopback HTTP, SFTP (no embedded password), or file://.
    UserConfigured,
};

struct TransferResult
{
    bool ok = false;
    std::vector<std::byte> body;
    std::string error;
};

/// A single HTTP GET. With an offset, max_bytes is also the exact requested range length.
struct StreamRequest
{
    std::size_t max_bytes;
    std::optional<std::uint64_t> offset{};
    std::string_view if_match{};
    bool accept_encoding = false;
    std::function<bool()> cancelled{};

    [[nodiscard]] std::string Range() const;
};

struct StreamResponse
{
    int status = 0;
    std::string etag{};
    std::string content_range{};
    std::vector<std::byte> body{};
    std::string error{};

    [[nodiscard]] std::string_view Text() const noexcept;
    [[nodiscard]] bool MatchesRange(std::uint64_t start, std::uint64_t count,
                                    std::uint64_t total) const;
};

[[nodiscard]] std::string QuoteETag(std::string_view tag);
[[nodiscard]] bool IsStrongETag(std::string_view tag) noexcept;
[[nodiscard]] std::string EncodePath(std::string_view path);

/// A browser request already running on the event loop. Destruction cancels the transfer.
class PendingStream
{
public:
    virtual ~PendingStream() = default;
    virtual StreamResponse Finish() = 0;
};

/// Abstract byte-transfer contract for catalog and pack consumers.
class ITransport
{
public:
    ITransport() = default;
    virtual ~ITransport() = default;

    ITransport(const ITransport&) = delete;
    ITransport& operator=(const ITransport&) = delete;
    ITransport(ITransport&&) = delete;
    ITransport& operator=(ITransport&&) = delete;

    [[nodiscard]] virtual bool Supports(TransportScheme scheme) const noexcept = 0;
    [[nodiscard]] virtual TransferResult
    Fetch(std::string_view uri, std::size_t max_bytes = kDefaultMaxTransferBytes,
          TransferPolicy policy = TransferPolicy::ReleaseOnly) const = 0;

    [[nodiscard]] virtual std::unique_ptr<PendingStream> BeginStream(std::string_view,
                                                                     StreamRequest) const
    {
        return nullptr;
    }

    /// Explicit stream endpoints only. No redirects or whole-file retry on a failed range.
    [[nodiscard]] virtual StreamResponse GetStream(std::string_view, StreamRequest) const
    {
        return {.error = "HTTP streaming unavailable"};
    }
};

[[nodiscard]] TransportScheme DetectScheme(std::string_view uri) noexcept;
[[nodiscard]] bool IsLoopbackHTTPURL(std::string_view uri) noexcept;
[[nodiscard]] bool IsAllowedSftpURL(std::string_view uri) noexcept;
[[nodiscard]] bool IsAllowedFileUri(std::string_view uri) noexcept;
[[nodiscard]] bool IsAllowedTransferUri(std::string_view uri, TransferPolicy policy) noexcept;

/// Converts an absolute or existing local filesystem path into a file:// URI; leaves URIs intact.
[[nodiscard]] std::string NormalizeSourceUri(std::string_view raw);
/// Decodes a validated file:// URI to a filesystem path.
[[nodiscard]] std::optional<std::filesystem::path> ResolveFileUri(std::string_view uri);
/// Resolves a relative pack reference against a catalog URI; leaves full URIs unchanged.
[[nodiscard]] std::string ResolveRelativeUri(std::string_view base_uri,
                                             std::string_view target_uri);

[[nodiscard]] std::shared_ptr<const ITransport> MakeFileTransport();
[[nodiscard]] std::shared_ptr<const ITransport> MakeDefaultTransport();
[[nodiscard]] const ITransport& DefaultTransport();

} // namespace platform::net
