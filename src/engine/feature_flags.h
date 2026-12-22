#pragma once

// Build-time feature switches shared by the engine, settings and UI layers.
#ifndef ENHANCED_SAVE_STATES
  #define ENHANCED_SAVE_STATES 0
#endif

namespace runtime
{
inline constexpr bool kSaveStatesEnabled = ENHANCED_SAVE_STATES != 0;
}
