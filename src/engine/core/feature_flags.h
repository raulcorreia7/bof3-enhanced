#pragma once

// Canonical build-time feature and platform switches normalized once into constexpr flags.
// Never #define the underlying macros here so existing #ifdef checks remain unaffected.

#include <string_view>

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

#if defined(__EMSCRIPTEN__) && !defined(__EMSCRIPTEN_PTHREADS__)
inline constexpr bool kSupportsBackgroundThreads = false;
#else
inline constexpr bool kSupportsBackgroundThreads = true;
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

#if defined(__linux__)
inline constexpr bool kPlatformLinux = true;
#else
inline constexpr bool kPlatformLinux = false;
#endif

#if defined(__APPLE__) && defined(__MACH__)
inline constexpr bool kPlatformMacos = true;
#else
inline constexpr bool kPlatformMacos = false;
#endif

inline constexpr bool kPlatformDesktopLinux = kPlatformLinux && !kPlatformAndroid;
inline constexpr bool kPlatformMobile = kPlatformAndroid || kPlatformWasm;
inline constexpr bool kRequiresDeferredSelfUpdate = kPlatformWindows;
inline constexpr bool kSupportsGlesRenderer = kPlatformMobile;
inline constexpr bool kSupportsDynamicModuleReload = !kPlatformAndroid && !kPlatformWasm;
inline constexpr char kPathListSeparator = kPlatformWindows ? ';' : ':';
inline constexpr std::string_view kExecutableSuffix = kPlatformWindows ? ".exe" : "";

#if defined(__x86_64__) || defined(_M_X64)
inline constexpr std::string_view kArchName = "x86_64";
#elif defined(__aarch64__) || defined(_M_ARM64)
inline constexpr std::string_view kArchName = "arm64";
#elif defined(__i386__) || defined(_M_IX86)
inline constexpr std::string_view kArchName = "x86";
#elif defined(__wasm__)
inline constexpr std::string_view kArchName = "wasm";
#else
inline constexpr std::string_view kArchName = "unknown";
#endif

inline constexpr std::string_view kPlatformTriple = []() constexpr -> std::string_view
{
    if constexpr (kPlatformWindows && kArchName == "x86_64")
    {
        return "windows-x64";
    }
    if constexpr (kPlatformWindows && kArchName == "arm64")
    {
        return "windows-arm64";
    }
    if constexpr (kPlatformMacos && kArchName == "arm64")
    {
        return "macos-arm64";
    }
    if constexpr (kPlatformMacos && kArchName == "x86_64")
    {
        return "macos-x64";
    }
    if constexpr (kPlatformAndroid && kArchName == "arm64")
    {
        return "android-arm64";
    }
    if constexpr (kPlatformDesktopLinux && kArchName == "arm64")
    {
        return "linux-arm64";
    }
    if constexpr (kPlatformDesktopLinux && kArchName == "x86_64")
    {
        return "linux-x64";
    }
    return "";
}();

} // namespace core
