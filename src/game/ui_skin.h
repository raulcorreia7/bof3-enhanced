#pragma once

#include "runtime/ui_skin.h"

#include <cstdint>
#include <span>

namespace game
{

[[nodiscard]] bool BakeFirstEmiSkin(std::span<const std::uint8_t> first_emi,
                                    machine::BakedUISkin& out);
[[nodiscard]] bool BakeBof3UISkin(std::span<const std::uint8_t> first_emi,
                                  std::span<const std::uint8_t> start_emi,
                                  machine::BakedUISkin& out);
[[nodiscard]] const machine::IUISkinProvider& Bof3UISkinProvider();

} // namespace game
