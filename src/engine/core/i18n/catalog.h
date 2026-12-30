#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace core::i18n
{

inline constexpr int kCatalogSchemaVersion = 1;
inline constexpr std::size_t kMaxCatalogBytes = 16UZ * 1024UZ * 1024UZ;
inline constexpr std::size_t kMaxTotalTableBytes = 64UZ * 1024UZ * 1024UZ;
inline constexpr std::size_t kMaxOutlineFontBytes = 16UZ * 1024UZ * 1024UZ;
inline constexpr std::size_t kMaxIdentifierBytes = 256U;
inline constexpr std::size_t kMaxTranslationBytes = 8192U;
inline constexpr std::size_t kMaxTables = 8192U;
inline constexpr std::size_t kMaxTableDepth = 8U;

using CatalogEntries = std::vector<std::pair<std::string, std::string>>;
using StringMap = std::map<std::string, std::string, std::less<>>;

[[nodiscard]] bool IsUnicodeScalar(std::uint32_t cp) noexcept;
[[nodiscard]] bool ValidKey(std::string_view id) noexcept;
[[nodiscard]] bool ValidValue(std::string_view text) noexcept;
[[nodiscard]] bool ValidEntry(std::string_view id, std::string_view value) noexcept;

[[nodiscard]] std::optional<std::string> ReadBoundedTextFile(const std::filesystem::path& path,
                                                             std::size_t limit);
[[nodiscard]] std::vector<std::uint8_t> ReadBoundedBinaryFile(const std::filesystem::path& path,
                                                              std::size_t limit);
[[nodiscard]] std::vector<std::filesystem::path>
SortedTomlFiles(const std::filesystem::path& directory, std::error_code& error);
[[nodiscard]] std::uint64_t ComputeTableDirFingerprint(const std::filesystem::path& directory);

class StringTable
{
public:
    [[nodiscard]] bool ParseToml(std::string_view data);
    [[nodiscard]] bool MergeToml(std::string_view data, std::size_t& remaining_bytes,
                                 bool allow_override);
    [[nodiscard]] bool MergeExtraTables(std::span<const std::string> extra_tables,
                                        std::size_t& remaining_bytes);
    [[nodiscard]] bool MergeTableFile(const std::filesystem::path& path,
                                      std::size_t& remaining_bytes, bool allow_override);
    [[nodiscard]] bool LoadDirectoryTables(const std::filesystem::path& directory);

    void AssignEntries(CatalogEntries entries);
    void InsertOrAssign(std::string key, std::string value);

    void Clear() noexcept { m_entries.clear(); }

    [[nodiscard]] std::optional<std::string_view> TryFind(std::string_view id) const noexcept;
    [[nodiscard]] bool ContainsPrefix(std::string_view prefix) const noexcept;

    [[nodiscard]] bool Empty() const noexcept { return m_entries.empty(); }

    [[nodiscard]] std::size_t Size() const noexcept { return m_entries.size(); }

    [[nodiscard]] const StringMap& Entries() const noexcept { return m_entries; }

    [[nodiscard]] bool operator==(const StringTable& other) const noexcept = default;

private:
    StringMap m_entries;
};

} // namespace core::i18n
