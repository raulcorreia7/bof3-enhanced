#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace psx
{
class IDiscSource;
}

namespace runtime
{
class OverlayRegistry;
struct ProgramImage;
}

namespace bof3
{

struct EmiLoaderBindings
{
    const char* exe_image_name = nullptr;
    const std::uint32_t* slot_lbas = nullptr;
    std::size_t slot_count = 0;
    std::uint32_t* step = nullptr;
    void (*on_transfer)(std::uint32_t base, std::uint32_t size) = nullptr;
};

// Tracks the pending executable during native CD callbacks. The original loader
// still owns sector copies and the transition to archive readiness.
class EmiLoader
{
public:
    bool Install(runtime::OverlayRegistry& registry, psx::IDiscSource& disc,
                 const EmiLoaderBindings& bindings);
    void ResetPending();
    void OnNextEntry(std::uint32_t emi_slot, std::uint8_t entry_slot) noexcept;
    int OnLoadEntry(std::uint32_t load_arg, std::uint32_t first_word, std::uint32_t bytes_left);

    static EmiLoader* Active() noexcept;
    static EmiLoader* SetActive(EmiLoader* loader) noexcept;

private:
    void ForgetClamped(std::uint32_t destination, std::uint32_t size) const;
    void SelectEntryCandidate(std::uint32_t load_arg, std::uint32_t first_word,
                              std::uint32_t bytes_left);

    runtime::OverlayRegistry* m_registry = nullptr;
    EmiLoaderBindings m_bindings{};
    const runtime::ProgramImage* m_entry_image = nullptr;
    std::int32_t m_pending_emi_slot = -1;
    std::int32_t m_pending_entry_slot = -1;
};

bool InstallEmiLoader(runtime::OverlayRegistry& registry, psx::IDiscSource& disc,
                      const EmiLoaderBindings& bindings);
void ResetEmiPending();

struct EmiTocEntry
{
    std::uint32_t size = 0U;
    std::uint32_t load_arg = 0U;
    std::uint32_t first_word = 0U;
    std::uint16_t type = 0U;
    std::uint32_t data_offset = 0U;
};

// Clears out_entries on failure. Offsets are relative to the complete archive.
[[nodiscard]] bool ParseEmiToc(std::span<const std::uint8_t> archive,
                               std::vector<EmiTocEntry>& out_entries);

[[nodiscard]] bool ResolveEmiAsset(std::string_view path, std::size_t entry,
                                   std::span<const std::uint8_t> archive, std::uint32_t& offset,
                                   std::uint32_t& size);

[[nodiscard]] bool ValidateEmiAsset(std::span<const std::uint8_t> original,
                                    std::span<const std::uint8_t> replacement);

[[nodiscard]] bool ResolveEmiAssetAbi(const char* path, std::size_t path_len, std::size_t entry,
                                      const std::uint8_t* archive, std::size_t archive_size,
                                      std::uint32_t* out_offset, std::uint32_t* out_size) noexcept;

[[nodiscard]] bool ValidateEmiAssetAbi(const std::uint8_t* original, std::size_t original_size,
                                       const std::uint8_t* replacement,
                                       std::size_t replacement_size) noexcept;

struct EmiEntryReplacement
{
    std::size_t entry = 0U;
    std::span<const std::uint8_t> bytes{};
};

// Synthesizes a valid virtual EMI container (MATH_TBL TOC + 2048-byte sector-aligned payloads)
// from a retail archive and any number of variable-sized entry replacements across all EMI types.
[[nodiscard]] bool BuildVirtualEmi(std::span<const std::uint8_t> base_archive,
                                   std::span<const EmiEntryReplacement> overrides,
                                   std::vector<std::uint8_t>& out_archive, std::string& error);

struct FastEmiStats
{
    std::uint64_t loads = 0U;
    std::uint64_t fallbacks = 0U;
    std::uint64_t cache_hits = 0U;
    std::uint64_t cache_misses = 0U;
    std::uint64_t lz77_decodes = 0U;
};

[[nodiscard]] bool DecodeEmiLz77(std::span<const std::uint8_t> packed, std::uint8_t* dest,
                                 std::size_t dest_cap, std::size_t* out_written = nullptr) noexcept;
void InvalidateFastEmiCache() noexcept;
[[nodiscard]] FastEmiStats GetFastEmiStats() noexcept;
void ResetFastEmiStats() noexcept;

} // namespace bof3
