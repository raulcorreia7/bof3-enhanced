#include "engine/platform/window/bundled_packs.h"

#include "engine/core/memory/raii.h"
#include "engine/core/text/strings.h"
#include <SDL3/SDL_system.h>

#include <android/asset_manager.h>
#include <android/asset_manager_jni.h>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <jni.h>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace platform
{
namespace
{

constexpr std::size_t kMaxStampBytes = 4096UZ;
constexpr std::size_t kMaxPackAssetBytes = 128UZ * 1024UZ * 1024UZ;

AAssetManager* ApkAssets(JNIEnv* env)
{
    const auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
    const auto cls = activity ? env->GetObjectClass(activity) : nullptr;
    const auto method =
        cls ? env->GetMethodID(cls, "getAssets", "()Landroid/content/res/AssetManager;") : nullptr;
    const auto assets = method ? env->CallObjectMethod(activity, method) : nullptr;
    return !env->ExceptionCheck() && assets ? AAssetManager_fromJava(env, assets) : nullptr;
}

// SDL resolves relative paths against extracted files before consulting the APK.
template <typename Buffer>
std::optional<Buffer> ReadApkAsset(AAssetManager* assets, std::string_view path,
                                   std::size_t max_bytes)
{
    const core::memory::UniqueHandle<AAsset, decltype(&AAsset_close)> asset(
        AAssetManager_open(assets, std::string(path).c_str(), AASSET_MODE_STREAMING), AAsset_close);
    if (!asset)
    {
        return std::nullopt;
    }
    const auto size = AAsset_getLength64(asset.get());
    if (size < 0 || std::cmp_greater(size, max_bytes))
    {
        return std::nullopt;
    }
    Buffer bytes(static_cast<std::size_t>(size), 0);
    std::size_t offset = 0;
    while (offset < bytes.size())
    {
        const int count = AAsset_read(asset.get(), bytes.data() + offset, bytes.size() - offset);
        if (count <= 0)
        {
            return std::nullopt;
        }
        offset += static_cast<std::size_t>(count);
    }
    return bytes;
}

} // namespace

void SyncAndroidBundledPacks(const std::filesystem::path& files_dir)
{
    if (files_dir.empty())
    {
        return;
    }
    auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    if (!env)
    {
        return;
    }
    // Keep the Java AssetManager reference alive until all native reads complete.
    constexpr jint kLocalRefs = 3;
    if (env->PushLocalFrame(kLocalRefs) < 0)
    {
        env->ExceptionClear();
        return;
    }
    const auto cleanup = core::memory::MakeScopeExit(
        [env]
        {
            env->ExceptionClear();
            env->PopLocalFrame(nullptr);
        });
    auto* assets = ApkAssets(env);
    if (!assets)
    {
        return;
    }
    const BundledPackSource source{
        .read_stamp = [assets]
        { return ReadApkAsset<std::string>(assets, "SOURCE", kMaxStampBytes).value_or(""); },
        .list_packs = [assets]() -> std::optional<std::vector<std::string>>
        {
            const auto text = ReadApkAsset<std::string>(assets, "PACKS", kMaxStampBytes);
            if (!text)
            {
                return std::nullopt;
            }
            std::vector<std::string> lines;
            for (const std::string_view line : core::string::SplitTrimmed(*text, '\n'))
            {
                lines.emplace_back(line);
            }
            return lines;
        },
        .read_pack = [assets](std::string_view asset_path)
        { return ReadApkAsset<std::vector<std::uint8_t>>(assets, asset_path, kMaxPackAssetBytes); },
    };
    (void)SyncBundledPacks(files_dir, source);
}

} // namespace platform
