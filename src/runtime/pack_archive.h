#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace engine
{
struct PackLimits
{
    std::size_t max_entries = 65536;
    std::uint64_t max_file_size = 64ULL * 1024 * 1024; // uncompressed, per entry
    std::uint64_t max_total_size = 1024ULL * 1024 * 1024; // uncompressed, whole archive
    std::uint64_t max_ratio = 1000; // uncompressed / compressed, per entry
};

enum class PackEntry : std::uint8_t
{
    missing,
    file,
    directory,
    hidden, // a file at an ancestor path hides everything below it
};

// Read-only PK4 (zip) archive. Open checks the central directory once: a malformed archive, an
// entry past a limit, an encrypted entry, an unsafe name or two names for one path fail it. Paths
// are case-insensitive, take '/' or '\' and may carry an ISO 9660 version (";1").
class PackArchive
{
public:
    PackArchive(const PackArchive&) = delete;
    PackArchive& operator=(const PackArchive&) = delete;
    ~PackArchive();

    [[nodiscard]] static std::unique_ptr<const PackArchive> Open(const std::filesystem::path& path,
                                                                 const PackLimits& limits = {});

    [[nodiscard]] std::vector<std::string_view> Files() const;
    [[nodiscard]] PackEntry Find(std::string_view path) const;
    // Size of a file; nullopt for a directory, a missing file or an invalid path.
    [[nodiscard]] std::optional<std::uint64_t> FileSize(std::string_view path) const;
    [[nodiscard]] std::optional<std::vector<std::byte>> ReadAll(std::string_view path,
                                                                std::size_t limit) const;
    [[nodiscard]] std::optional<std::size_t> Read(std::string_view path, std::uint64_t offset,
                                                  std::span<std::byte> out) const;

private:
    struct State;
    explicit PackArchive(std::unique_ptr<State> state);
    std::unique_ptr<State> state_;
};

// Ordered packs; the last added that claims a path decides it.
class PackSet
{
public:
    void Add(std::unique_ptr<const PackArchive> pack);
    [[nodiscard]] std::optional<std::uint64_t> FileSize(std::string_view path) const;
    [[nodiscard]] std::optional<std::vector<std::byte>> ReadAll(std::string_view path,
                                                                std::size_t limit) const;
    [[nodiscard]] std::optional<std::size_t> Read(std::string_view path, std::uint64_t offset,
                                                  std::span<std::byte> out) const;

private:
    [[nodiscard]] const PackArchive* Resolve(std::string_view path) const;
    std::vector<std::unique_ptr<const PackArchive>> packs_;
};
} // namespace engine
