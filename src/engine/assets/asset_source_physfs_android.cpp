#include "engine/assets/asset_source_backend.h"

#include <physfs.h>

namespace runtime::detail
{

bool InitPhysFsPlatform(const AndroidInitContext& ctx) noexcept
{
    PHYSFS_AndroidInit android_init{};
    const char* init_arg = nullptr;
    if (ctx.jni_env != nullptr && ctx.activity != nullptr)
    {
        android_init.jnienv = ctx.jni_env;
        android_init.context = ctx.activity;
        init_arg = reinterpret_cast<const char*>(&android_init);
    }
    return PHYSFS_isInit() != 0 || PHYSFS_init(init_arg) != 0;
}

} // namespace runtime::detail
