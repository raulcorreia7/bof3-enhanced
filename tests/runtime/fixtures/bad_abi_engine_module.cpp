#include "engine/platform/os/os.h"

#include <cstddef>
#include <cstdint>

namespace
{

struct TestHost
{
    std::uint32_t magic = 0U;
    std::uint32_t abi_version = 0U;
    std::size_t struct_size = 0U;
    int* shutdown_counter = nullptr;
};

struct TestDescriptor
{
    std::uint32_t magic = 0U;
    std::uint32_t abi_version = 0U;
    std::size_t struct_size = 0U;
    int value = 0;
    void (*on_shutdown)() = nullptr;
};

} // namespace

extern "C" CORE_EXPORT bool TestEngineModuleInit(const TestHost*, TestDescriptor* out)
{
    if (out == nullptr)
    {
        return false;
    }
    *out = TestDescriptor{
        .magic = 0xDEADBEEFU,
        .abi_version = 99U,
        .struct_size = sizeof(TestDescriptor),
        .value = -1,
        .on_shutdown = nullptr,
    };
    return true;
}
