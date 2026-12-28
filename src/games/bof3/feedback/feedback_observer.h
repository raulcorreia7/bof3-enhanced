#pragma once

#include "sdk/runtime/feedback.h"

#include <cstdint>

namespace bof3
{

void SetFeedbackEnabled(std::uint32_t mask) noexcept;
bool PollFeedback(runtime::FeedbackEvent& out) noexcept;
void ResetFeedback() noexcept;

} // namespace bof3
