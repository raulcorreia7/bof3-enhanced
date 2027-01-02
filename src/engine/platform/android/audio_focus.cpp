#include "engine/platform/audio/audio_platform_hooks.h"

#include <jni.h>
#include <mutex>
#include <optional>

namespace platform::audio::detail
{
namespace
{

std::mutex s_bridge_mutex;
PlatformAudioBridge* s_active_bridge = nullptr;

} // namespace

void RegisterActiveAudioBridge(PlatformAudioBridge* bridge)
{
    const std::scoped_lock lock(s_bridge_mutex);
    s_active_bridge = bridge;
}

void UnregisterActiveAudioBridge(PlatformAudioBridge* bridge)
{
    const std::scoped_lock lock(s_bridge_mutex);
    if (s_active_bridge == bridge)
    {
        s_active_bridge = nullptr;
    }
}

std::optional<std::uint32_t> PendingWorkletSampleRate() noexcept
{
    return std::nullopt;
}

} // namespace platform::audio::detail

extern "C" JNIEXPORT void JNICALL Java_org_bof3_port_Game_nativeSetAudioFocusState(
    [[maybe_unused]] JNIEnv* env, [[maybe_unused]] jclass clazz, jint state)
{
    namespace detail = platform::audio::detail;
    const std::scoped_lock lock(detail::s_bridge_mutex);
    if (detail::s_active_bridge != nullptr)
    {
        detail::s_active_bridge->SetAndroidFocusState(static_cast<int>(state));
    }
}
