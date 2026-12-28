#include "engine/assets/asset_source_backend.h"

#include <physfs.h>

namespace runtime::detail
{

bool InitPhysFsPlatform(const AndroidInitContext& /*ctx*/) noexcept
{
    return PHYSFS_isInit() != 0 || PHYSFS_init(nullptr) != 0;
}

} // namespace runtime::detail
