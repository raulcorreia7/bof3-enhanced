#pragma once

#include "engine/updater/content.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace runtime::detail
{

inline constexpr std::size_t kContentSHA256HexChars = 64U;

[[nodiscard]] bool HashFile(const std::filesystem::path& path, std::uint64_t& size_out,
                            std::string& hash_out);
[[nodiscard]] bool SafeRelativePath(std::string_view path) noexcept;
[[nodiscard]] bool IsProtectedContentPath(std::string_view path) noexcept;
[[nodiscard]] bool ValidContentURL(std::string_view url, bool custom) noexcept;
[[nodiscard]] std::string JoinRelative(std::string_view base, std::string_view child);
[[nodiscard]] std::string RootName(ContentRoot root);
[[nodiscard]] std::string NormalizeSha(std::string_view sha);
[[nodiscard]] std::string SourceDigest(const ContentEntry& entry);

} // namespace runtime::detail
