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

namespace machine
{
struct ArchiveEntryOverride;
class OverlayRegistry;
struct ProgramImage;
}

namespace game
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
    bool Install(machine::OverlayRegistry& registry, psx::IDiscSource& disc,
                 const EmiLoaderBindings& bindings);
    void ResetPending();
    void OnNextEntry(std::int32_t emi_slot, std::int32_t entry_slot, std::uint32_t type,
                     std::uint32_t load_arg, std::uint32_t first_word, std::uint32_t size) noexcept;
    int OnLoadEntry(std::uint32_t load_arg, std::uint32_t first_word, std::uint32_t bytes_left);

    static EmiLoader* Active() noexcept;
    static EmiLoader* SetActive(EmiLoader* loader) noexcept;

private:
    void ForgetClamped(std::uint32_t destination, std::uint32_t size) const;
    void SelectEntryCandidate(std::uint32_t load_arg, std::uint32_t first_word,
                              std::uint32_t bytes_left);

    machine::OverlayRegistry* m_registry = nullptr;
    EmiLoaderBindings m_bindings{};
    const machine::ProgramImage* m_entry_image = nullptr;
    std::int32_t m_pending_emi_slot = -1;
    std::int32_t m_pending_emi_entry = -1;
};

bool InstallEmiLoader(machine::OverlayRegistry& registry, psx::IDiscSource& disc,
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
[[nodiscard]] bool BuildVirtualArchive(std::span<const std::uint8_t> base_archive,
                                       std::span<const machine::ArchiveEntryOverride> overrides,
                                       std::vector<std::uint8_t>& out_archive, std::string& error);

} // namespace game
