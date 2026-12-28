#pragma once

#include "engine/assets/asset_source.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace runtime::detail
{
using runtime::AndroidInitContext;
using runtime::AssetLimits;
using runtime::MountPriority;
inline constexpr std::size_t kReadChunkBytes = 16UZ * 1024UZ;

struct BackendState;

struct BackendDeleter
{
    void operator()(BackendState* state) const noexcept;
};

using BackendPtr = std::unique_ptr<BackendState, BackendDeleter>;

void SetError(std::string* error_out, std::string message);
[[nodiscard]] std::optional<std::string> ResolveMountUTF8(const std::filesystem::path& path,
                                                          std::string* error_out);

[[nodiscard]] BackendPtr Create();
void SetAndroidInitContext(AndroidInitContext context) noexcept;
[[nodiscard]] bool InitPhysFsPlatform(const AndroidInitContext& ctx) noexcept;
void UnmountAll(BackendState& state);
[[nodiscard]] bool Mount(BackendState& state, const AssetLimits& limits,
                         const std::filesystem::path& path, MountPriority priority,
                         std::string* error_out);
[[nodiscard]] std::size_t MountCount(const BackendState& state) noexcept;
[[nodiscard]] bool Exists(const BackendState& state, std::string_view normalized);
[[nodiscard]] std::optional<std::uint64_t> FileSize(const BackendState& state,
                                                    std::string_view normalized);
[[nodiscard]] std::optional<std::vector<std::uint8_t>>
ReadEntry(const BackendState& state, std::string_view normalized, std::uint64_t effective_limit);
[[nodiscard]] std::optional<std::size_t> ReadAt(const BackendState& state,
                                                const AssetLimits& limits,
                                                std::string_view normalized, std::uint64_t offset,
                                                std::span<std::uint8_t> out);
[[nodiscard]] std::vector<std::string> Enumerate(const BackendState& state,
                                                 std::string_view normalized_dir);
} // namespace runtime::detail
