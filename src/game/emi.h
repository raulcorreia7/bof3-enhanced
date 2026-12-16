#pragma once

#include "console/cdrom/disc.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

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
    psx::DiscCatalog catalog{};
    std::uint32_t* step = nullptr;
    int (*find_emi_image)(int slot, int entry) = nullptr;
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
    std::uint32_t ArchiveLba(std::uint32_t slot, std::uint32_t fallback) const;
    void OnNextEntry(std::int32_t emi_slot, std::int32_t toc_slot) noexcept;
    int OnLoadEntry(std::uint32_t load_arg, std::uint32_t first_word, std::uint32_t bytes_left);

    static EmiLoader* Active() noexcept;
    static EmiLoader* SetActive(EmiLoader* loader) noexcept;

private:
    const machine::ProgramImage* FindEmiImage(int slot, int entry) const;
    void ForgetClamped(std::uint32_t destination, std::uint32_t size) const;
    void SelectEntryCandidate(std::uint32_t load_arg, std::uint32_t first_word,
                              std::uint32_t bytes_left);

    machine::OverlayRegistry* m_registry = nullptr;
    std::vector<std::uint32_t> m_archive_lbas;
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

class IEMI
{
public:
    virtual ~IEMI() = default;
    [[nodiscard]] virtual std::span<const std::uint8_t> Bytes() const noexcept = 0;
    [[nodiscard]] virtual std::span<const EmiTocEntry> Toc() const noexcept = 0;
    [[nodiscard]] std::span<const std::uint8_t> Payload(std::size_t entry) const noexcept;
};

class EMI final : public IEMI
{
public:
    // The retail archive bytes must outlive the view.
    explicit EMI(std::span<const std::uint8_t> bytes);

    [[nodiscard]] std::span<const std::uint8_t> Bytes() const noexcept override { return m_bytes; }

    [[nodiscard]] std::span<const EmiTocEntry> Toc() const noexcept override { return m_toc; }

private:
    std::span<const std::uint8_t> m_bytes;
    std::vector<EmiTocEntry> m_toc;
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

class VEMI final : public IEMI
{
public:
    [[nodiscard]] bool Build(const IEMI& base, std::span<const EmiEntryReplacement> overrides,
                             std::string& error);

    [[nodiscard]] std::span<const std::uint8_t> Bytes() const noexcept override { return m_bytes; }

    [[nodiscard]] std::span<const EmiTocEntry> Toc() const noexcept override { return m_toc; }

    [[nodiscard]] std::vector<std::uint8_t> TakeBytes() &&;

private:
    std::vector<std::uint8_t> m_bytes;
    std::vector<EmiTocEntry> m_toc;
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
