#pragma once

#include "sdk/runtime/images.h"
#include "sdk/runtime/overlay_registry.h"

#include <cstdint>
#include <span>

namespace bof3
{

[[nodiscard]] std::span<const runtime::ProgramImage> NativeProgramImages();
[[nodiscard]] std::span<const runtime::StateRegion> NativeStateRegions();
[[nodiscard]] std::span<const runtime::StatePointerSpan> NativePointerSpans();
[[nodiscard]] runtime::OverlayRegistry::SlotHooks NativeSlotHooks();
[[nodiscard]] std::uint32_t* NativeEmiStepPtr();
void NativeResetAll();

} // namespace bof3
