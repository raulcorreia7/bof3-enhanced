#pragma once

#include "runtime/feedback.h"

#include <cstdint>

namespace game
{

void SetFeedbackEnabled(std::uint32_t mask) noexcept;
bool PollFeedback(machine::FeedbackEvent& out) noexcept;
void ResetFeedback() noexcept;

} // namespace game
