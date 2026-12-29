#pragma once

#include "sdk/runtime/ui_skin.h"

#include <cstdint>
#include <span>

namespace bof3
{

[[nodiscard]] bool BakeFirstEmiSkin(std::span<const std::uint8_t> first_emi,
                                    runtime::BakedUISkin& out);
[[nodiscard]] bool BakeUISkin(std::span<const std::uint8_t> first_emi,
                              std::span<const std::uint8_t> start_emi, runtime::BakedUISkin& out);
[[nodiscard]] const runtime::UISkinProviderApi& UISkinProvider() noexcept;

} // namespace bof3
