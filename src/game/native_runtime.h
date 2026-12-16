#pragma once

#include "runtime/images.h"
#include "runtime/overlay_registry.h"

#include <cstdint>
#include <span>

namespace game
{

[[nodiscard]] std::span<const machine::ProgramImage> NativeProgramImages();
[[nodiscard]] std::span<const machine::StateRegion> NativeStateRegions();
[[nodiscard]] std::span<const machine::StatePointerSpan> NativePointerSpans();
[[nodiscard]] machine::OverlayRegistry::SlotHooks NativeSlotHooks();
[[nodiscard]] std::uint32_t* NativeEmiStepPtr();
[[nodiscard]] int NativeEmiImageIndex(int slot, int entry);
void NativeResetAll();
int NativeRegisterSymbolOverride(std::uint32_t guest_addr, void (*fn)()) noexcept;
void NativeUnregisterSymbolOverride(std::uint32_t guest_addr) noexcept;
void NativeClearSymbolOverrides() noexcept;

} // namespace game
