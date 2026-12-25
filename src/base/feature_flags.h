#pragma once

// Canonical build-time feature and platform switches normalized once into constexpr flags.
// Never #define the underlying macros here so existing #ifdef checks remain unaffected.

namespace core
{

#if defined(ENHANCED_SAVE_STATES) && (ENHANCED_SAVE_STATES + 0) != 0
inline constexpr bool kSaveStatesEnabled = true;
#else
inline constexpr bool kSaveStatesEnabled = false;
#endif

#if defined(ENHANCED_PK4) && (ENHANCED_PK4 + 0) != 0
inline constexpr bool kPk4Enabled = true;
#else
inline constexpr bool kPk4Enabled = false;
#endif

#if defined(ENHANCED_RETROACHIEVEMENTS) && (ENHANCED_RETROACHIEVEMENTS + 0) != 0
inline constexpr bool kRetroAchievementsEnabled = true;
#else
inline constexpr bool kRetroAchievementsEnabled = false;
#endif

#if defined(BOF3_HAS_UPDATER) && (BOF3_HAS_UPDATER + 0) != 0
inline constexpr bool kUpdaterEnabled = true;
#else
inline constexpr bool kUpdaterEnabled = false;
#endif

#if defined(BOF3_HAS_HTTP) && (BOF3_HAS_HTTP + 0) != 0
inline constexpr bool kHttpEnabled = true;
#else
inline constexpr bool kHttpEnabled = false;
#endif

#if defined(ENGINE_TEXTURE_PACK) && (ENGINE_TEXTURE_PACK + 0) != 0
inline constexpr bool kTexturePackEnabled = true;
#else
inline constexpr bool kTexturePackEnabled = false;
#endif

#if defined(ENGINE_MOD_MANAGER) && (ENGINE_MOD_MANAGER + 0) != 0
inline constexpr bool kModManagerEnabled = true;
#else
inline constexpr bool kModManagerEnabled = false;
#endif

#if defined(ENHANCED_SHARED_GAME_MODULE) && (ENHANCED_SHARED_GAME_MODULE + 0) != 0
inline constexpr bool kSharedGameModuleEnabled = true;
#else
inline constexpr bool kSharedGameModuleEnabled = false;
#endif

#if defined(BOF3_DYNAMIC_UI_MODULE) && (BOF3_DYNAMIC_UI_MODULE + 0) != 0
inline constexpr bool kDynamicUIModuleEnabled = true;
#else
inline constexpr bool kDynamicUIModuleEnabled = false;
#endif

#if defined(__ANDROID__)
inline constexpr bool kPlatformAndroid = true;
#else
inline constexpr bool kPlatformAndroid = false;
#endif

#if defined(__EMSCRIPTEN__)
inline constexpr bool kPlatformWasm = true;
#else
inline constexpr bool kPlatformWasm = false;
#endif

#if defined(_WIN32)
inline constexpr bool kPlatformWindows = true;
#else
inline constexpr bool kPlatformWindows = false;
#endif

inline constexpr bool kPlatformMobile = kPlatformAndroid || kPlatformWasm;

} // namespace core
