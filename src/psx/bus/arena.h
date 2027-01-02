#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace psx
{

inline constexpr std::size_t kArenaCount = 16U;
inline constexpr std::size_t kArenaAlign = 16U;
inline constexpr std::uint32_t kArenaRangeBase = 0x80010000U;
inline constexpr std::uint32_t kArenaRangeEnd = 0x80140000U;
inline constexpr std::size_t kArenaTotalBytes = kArenaRangeEnd - kArenaRangeBase;
inline constexpr std::uint32_t kArenaScratchpadBase = 0x1F800000U;
inline constexpr std::size_t kArenaScratchpadBytes = 0x400U;

enum class ArenaID : std::uint8_t
{
    Text = 0,
    GfxPrim = 1,
    AreaHeight = 2,
    Palette = 3,
    PaletteWork = 4,
    PartySprites = 5,
    SaveSlotRow = 6,
    BmagicScripts = 7,
    AreaScripts = 8,
    Scenes = 9,
    Encounter = 10,
    AreaWork = 11,
    BattleScripts = 12,
    AreaCode = 13,
    MapBundle = 14,
    SndHeap = 15,
    Scratchpad = 16,
};

struct ArenaDesc
{
    ArenaID id = ArenaID::Text;
    std::string_view name{};
    std::uint32_t ps1_base = 0U;
    std::uint32_t size = 0U;
};

inline constexpr std::array<ArenaDesc, kArenaCount> kArenaTable{{
    {ArenaID::Text, "text", 0x80010000U, 0x010000U},
    {ArenaID::GfxPrim, "gfx_prim", 0x80020000U, 0x012000U},
    {ArenaID::AreaHeight, "area_height", 0x80032000U, 0x001800U},
    {ArenaID::Palette, "palette", 0x80033800U, 0x004000U},
    {ArenaID::PaletteWork, "palette_work", 0x80037800U, 0x004000U},
    {ArenaID::PartySprites, "party_sprites", 0x8003B800U, 0x086EA0U},
    {ArenaID::SaveSlotRow, "save_slot_row", 0x800C26A0U, 0x001160U},
    {ArenaID::BmagicScripts, "bmagic_scripts", 0x800C3800U, 0x010000U},
    {ArenaID::AreaScripts, "area_scripts", 0x800D3800U, 0x010000U},
    {ArenaID::Scenes, "scenes", 0x800E3800U, 0x000800U},
    {ArenaID::Encounter, "encounter", 0x800E4000U, 0x000800U},
    {ArenaID::AreaWork, "area_work", 0x800E4800U, 0x00C000U},
    {ArenaID::BattleScripts, "battle_scripts", 0x800F0800U, 0x004800U},
    {ArenaID::AreaCode, "area_code", 0x800F5000U, 0x00F000U},
    {ArenaID::MapBundle, "map_bundle", 0x80104000U, 0x016000U},
    {ArenaID::SndHeap, "snd_heap", 0x8011A000U, 0x026000U},
}};

// Host-only transfer metadata. A reference can be queued, but access requires a live borrow.
struct ArenaReference
{
    ArenaID owner;
    std::uint32_t address;
    std::size_t size;
    std::size_t alignment;
    std::uint64_t generation;
};

// Lifetime totals for checked transfers only. Excluded from canonical snapshots.
// Each high-water mark is the greatest exclusive byte offset reached in that owner.
struct ArenaDiagnostics
{
    std::array<std::size_t, kArenaCount + 1U> high_water_bytes{};
    std::uint64_t stale_references = 0U;
};

class MemoryArenas;

class ArenaBorrow
{
public:
    ArenaBorrow(const ArenaBorrow&) = delete;
    ArenaBorrow& operator=(const ArenaBorrow&) = delete;
    ~ArenaBorrow();

    [[nodiscard]] std::span<std::uint8_t> Bytes() const noexcept { return m_bytes; }

private:
    friend class MemoryArenas;
    ArenaBorrow() = default;
    ArenaBorrow(MemoryArenas& arenas, std::span<std::uint8_t> bytes) noexcept;

    MemoryArenas* m_arenas = nullptr;
    std::span<std::uint8_t> m_bytes{};
};

class MemoryArenas
{
public:
    MemoryArenas() noexcept;
    ~MemoryArenas();
    MemoryArenas(const MemoryArenas&) = delete;
    MemoryArenas& operator=(const MemoryArenas&) = delete;

    // Stamp a guest interval with this timeline. Borrow checks the owner, nonzero extent
    // and power-of-two alignment (up to kArenaAlign) against both guest and host layout.
    [[nodiscard]] ArenaReference Reference(ArenaID owner, std::uint32_t address, std::size_t size,
                                           std::size_t alignment = 1U) const noexcept;
    // Invalid references yield an empty byte span. The arena must outlive the borrow,
    // and the borrow must outlive the transfer.
    [[nodiscard]] ArenaBorrow Borrow(ArenaReference ref) noexcept;

    [[nodiscard]] const ArenaDiagnostics& Diagnostics() const noexcept { return m_diagnostics; }

    // A transfer through any alias of the external buffers pins the backing.
    [[nodiscard]] bool HasBorrows() const noexcept;

    // Reset and rebind invalidate prior references. Both fail unchanged during a borrow.
    [[nodiscard]] bool TryReset() noexcept;
    // Null spans select owned storage. External buffers must be aligned, disjoint and
    // cover the slab and scratchpad (including kArenaAlign bytes of host padding).
    [[nodiscard]] bool TryBindExternal(std::span<std::uint8_t> slab,
                                       std::span<std::uint8_t> scratchpad) noexcept;

    void Reset() noexcept;
    void BindExternal(std::uint8_t* slab, std::uint8_t* scratchpad) noexcept;

    [[nodiscard]] bool HasOwnSlab() const noexcept { return m_slab != nullptr; }

    [[nodiscard]] std::span<std::uint8_t> Region(ArenaID id) noexcept;
    [[nodiscard]] std::span<const std::uint8_t> Region(ArenaID id) const noexcept;
    [[nodiscard]] std::span<std::uint8_t> Scratchpad() noexcept;
    [[nodiscard]] std::span<const std::uint8_t> Scratchpad() const noexcept;
    [[nodiscard]] std::span<const std::uint8_t> ExternalScratchpad() const noexcept;

    [[nodiscard]] std::uint8_t* Resolve(std::uint32_t ps1_addr) noexcept;
    [[nodiscard]] const std::uint8_t* Resolve(std::uint32_t ps1_addr) const noexcept;
    [[nodiscard]] std::uint32_t GuestAddress(const void* host) const noexcept;

    [[nodiscard]] static constexpr std::size_t SnapshotSize() noexcept
    {
        return kArenaTotalBytes + kArenaScratchpadBytes;
    }

    [[nodiscard]] bool CanonicalizeScratchpad(std::span<std::uint8_t> out) const noexcept;
    [[nodiscard]] bool RestoreCanonicalScratchpad(std::span<const std::uint8_t> in) noexcept;
    [[nodiscard]] bool CaptureSnapshot(std::vector<std::uint8_t>& out) const;
    [[nodiscard]] bool RestoreSnapshot(std::span<const std::uint8_t> in) noexcept;

private:
    struct alignas(kArenaAlign) AlignedBlock
    {
        std::array<std::uint8_t, kArenaAlign> bytes{};
    };

    static constexpr std::size_t kArenaBlockCount = kArenaTotalBytes / kArenaAlign;

    friend class ArenaBorrow;
    friend bool TryBindDefaultArenas(std::span<std::uint8_t> slab,
                                     std::span<std::uint8_t> scratchpad) noexcept;

    void InvalidateReferences() noexcept;
    [[nodiscard]] bool SharesBacking(const MemoryArenas& other) const noexcept;

    [[nodiscard]] bool CanBind(std::span<std::uint8_t> slab,
                               std::span<std::uint8_t> scratchpad) const noexcept;
    void EnsureOwnSlab() const;
    [[nodiscard]] std::uint8_t* SlabData() noexcept;
    [[nodiscard]] const std::uint8_t* SlabData() const noexcept;
    [[nodiscard]] std::uint8_t* ScratchpadData() noexcept;
    [[nodiscard]] const std::uint8_t* ScratchpadData() const noexcept;

    struct MetadataLayout
    {
        std::uint64_t generation;
        std::size_t borrows;
        ArenaDiagnostics diagnostics;
        std::unique_ptr<AlignedBlock[]> slab;
        std::uint8_t* external_slab;
        std::uint8_t* external_scratchpad;
    };

    static constexpr std::size_t kMetaRemainder = sizeof(MetadataLayout) % kArenaAlign;
    static constexpr std::size_t kMetaTailPadding =
        kMetaRemainder == 0U ? kArenaAlign : (kArenaAlign - kMetaRemainder);

    alignas(
        kArenaAlign) std::array<std::uint8_t, kArenaScratchpadBytes + kArenaAlign> m_scratchpad{};
    std::uint64_t m_generation;
    std::size_t m_borrows = 0U;
    ArenaDiagnostics m_diagnostics{};
    mutable std::unique_ptr<AlignedBlock[]> m_slab;
    std::uint8_t* m_external_slab = nullptr;
    std::uint8_t* m_external_scratchpad = nullptr;
    [[maybe_unused]] std::array<std::byte, kMetaTailPadding> m_tail_padding{};
};

[[nodiscard]] MemoryArenas* ActiveArenas();
MemoryArenas* SetActiveArenas(MemoryArenas* arenas) noexcept;
// Check both bindings before publishing either. A failed bind preserves both timelines.
[[nodiscard]] bool TryBindDefaultArenas(std::span<std::uint8_t> slab,
                                        std::span<std::uint8_t> scratchpad) noexcept;
void BindDefaultArenas(std::uint8_t* slab, std::uint8_t* scratchpad) noexcept;

} // namespace psx

// NOLINTBEGIN(readability-identifier-naming)
extern "C"
{
    void* Psx_ArenaBase(std::uint32_t arena_id);
    std::uint32_t Psx_ArenaSize(std::uint32_t arena_id);
    void* Psx_ScratchpadBase(void);
}
// NOLINTEND(readability-identifier-naming)
