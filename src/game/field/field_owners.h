#pragma once

#ifdef __cplusplus
namespace bof3
{
void RegisterFieldOwners() noexcept;
}

extern "C"
{
#endif

    int HasRecentFieldOwners(void);

#ifdef __cplusplus
}
#endif
