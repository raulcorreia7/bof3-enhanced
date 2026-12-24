# Build feature options and platform-derived defaults.

option(BOF3_ANDROID_APP "Build shared libraries for the Android SDL activity" OFF)
if(BOF3_ANDROID_APP AND NOT ANDROID)
    message(FATAL_ERROR "BOF3_ANDROID_APP requires the Android NDK toolchain")
endif()
option(BOF3_SDL "Build SDL3 desktop providers and applications" ON)
option(BOF3_ENHANCED "Build the Enhanced desktop application" ON)
option(BOF3_CLASSIC "Build the minimal portable Classic desktop application" ON)
option(BOF3_RETROACHIEVEMENTS "Build RetroAchievements integration with rcheevos" OFF)
if(EMSCRIPTEN)
    set(BOF3_RETROACHIEVEMENTS OFF)
endif()
set(BOF3_DEPS_CACHE "" CACHE PATH "Optional shared offline dependency cache directory")
option(BOF3_SIM "Build optional simulation harness library (src/runtime)" ON)
option(BOF3_BALANCE_SIM "Build opt-in data-driven balance tuning simulator" OFF)
option(BOF3_PREFER_SYSTEM_LIBS "Prefer installed SDL3, toml++ and libzip for local builds" OFF)
option(BOF3_USE_SPDLOG "Use installed spdlog for log sinks (falls back to built-in logger when absent)" ON)
option(BOF3_USE_PHYSFS "Use installed PhysFS for AssetSource VFS (falls back to built-in VFS when absent)" ON)
option(BOF3_TRACY "Enable Tracy profiler instrumentation when Tracy is installed" OFF)
option(BOF3_ENABLE_WUFFS "Enable Wuffs-first image decoding when Wuffs is available" OFF)
option(BOF3_SAVE_STATES "Build rewind, save-state slots, suspend, crash backup and area autosave" OFF)
add_compile_definitions(ENHANCED_SAVE_STATES=$<BOOL:${BOF3_SAVE_STATES}>)
option(BOF3_EXTRA_SCENE_PRESETS "Build extra Atmosphere scene presets (Cinematic GI, Christmas, Night, Golden Hour, Rainy Evening)" OFF)
add_compile_definitions(ENHANCED_EXTRA_SCENE_PRESETS=$<BOOL:${BOF3_EXTRA_SCENE_PRESETS}>)
option(ENHANCED_EXPERIMENTAL_BUILTIN_ATMOSPHERES "Build experimental built-in per-area atmosphere presets" OFF)
add_compile_definitions(ENHANCED_BUILTIN_ATMOSPHERES=$<BOOL:${ENHANCED_EXPERIMENTAL_BUILTIN_ATMOSPHERES}>)

set(_desktop_mods OFF)
if(ENHANCED_BUILD_GAME AND BOF3_ENHANCED AND BOF3_SDL
   AND CMAKE_SYSTEM_NAME MATCHES "^(Windows|Darwin|Linux)$")
    set(_desktop_mods ON)
endif()
option(BOF3_PK4 "Enable read-only PK4 mounts in Enhanced" ${_desktop_mods})

# Desktop and Android engines always load the game layer as a separate shared library (no static
# fallback). iOS keeps static linking because its app bundle packages a single native binary.
set(ENHANCED_SHARED_GAME_MODULE OFF)
if(ENHANCED_BUILD_GAME AND BOF3_SDL AND NOT IOS AND NOT EMSCRIPTEN
   AND (BOF3_ANDROID_APP OR CMAKE_SYSTEM_NAME MATCHES "^(Windows|Darwin|Linux)$"))
    set(ENHANCED_SHARED_GAME_MODULE ON)
endif()
