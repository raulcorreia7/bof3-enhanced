#pragma once

#include "runtime/ui_skin.h"

#include <cstdint>
#include <span>

namespace game
{

[[nodiscard]] bool BakeFirstEmiSkin(std::span<const std::uint8_t> first_emi,
                                    machine::BakedUiSkin& out);
[[nodiscard]] bool BakeBof3UiSkin(std::span<const std::uint8_t> first_emi,
                                  std::span<const std::uint8_t> start_emi,
                                  machine::BakedUiSkin& out);
[[nodiscard]] const machine::IUiSkinProvider& Bof3UiSkinProvider();

} // namespace game
