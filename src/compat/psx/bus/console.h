#pragma once

#include "compat/psx/bus/arena.h"
#include "compat/psx/cdrom/cd.h"
#include "compat/psx/cdrom/cd_xa.h"
#include "compat/psx/cdrom/xa_decoder.h"
#include "compat/psx/kernel/vsync.h"
#include "compat/psx/memcard/memcard.h"
#include "compat/psx/spu/spu.h"

namespace psx
{

struct Console
{
    Console();

    void Init();
    void SoftReset();
    void Shutdown();

    SPU spu{};
    XaDecoder xa{};
    CdDrive cd{};
    MemoryCards memcards{};
    EventKernel events{};
    MemoryArenas arenas{};
};

[[nodiscard]] bool HasActiveConsole() noexcept;
[[nodiscard]] Console* ActiveConsole();
Console* SetActiveConsole(Console* console) noexcept;

// Narrow host-side memory accessors so runtime/platform layers never include
// internal bus headers (address_space.h / arena.h) directly.
[[nodiscard]] std::span<const std::uint8_t> ActiveArenaRamSpan() noexcept;
[[nodiscard]] bool CanonicalizeActiveScratchpad(std::span<std::uint8_t> out) noexcept;
[[nodiscard]] std::uint8_t* ResolveGuestByte(std::uint32_t address) noexcept;
[[nodiscard]] std::uint32_t TryPackGuestAddress(const void* host) noexcept;
[[nodiscard]] bool IsValidConsoleGuestAddress(std::uint32_t address) noexcept;
[[nodiscard]] bool FitsConsoleSnapshotRegion(std::uint32_t address, std::uint64_t size) noexcept;
[[nodiscard]] std::span<const std::uint8_t> ConsoleLowGuestRam() noexcept;
[[nodiscard]] bool RestoreConsoleLowGuestRam(std::span<const std::uint8_t> bytes) noexcept;
void ResetConsoleGuestRam() noexcept;
void SeedConsoleKernelRam();
void SetConsoleStaticImageAnchor(const void* anchor) noexcept;
[[nodiscard]] bool ConsoleHasGPUTagHostFallback() noexcept;
void ClearConsoleGPUTagHostFallback() noexcept;

}
