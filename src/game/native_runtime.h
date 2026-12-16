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
void NativeResetAll();

} // namespace game
