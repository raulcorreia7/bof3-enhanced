#pragma once

// Build-time feature switches shared by the engine, settings and UI layers.
#ifndef BOF3_SAVE_STATES
  #define BOF3_SAVE_STATES 0
#endif

namespace engine
{
inline constexpr bool kSaveStatesEnabled = BOF3_SAVE_STATES != 0;
}
