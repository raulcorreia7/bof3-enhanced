#include "engine/platform/os/os.h"

#include <cstddef>
#include <cstdint>

namespace
{

constexpr std::uint32_t kTestEngineMagic = 0x54454D44U;
constexpr std::uint32_t kTestEngineABIVersion = 1U;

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

int* s_shutdown_counter = nullptr;

void OnShutdown()
{
    if (s_shutdown_counter != nullptr)
    {
        ++(*s_shutdown_counter);
    }
}

} // namespace

extern "C" CORE_EXPORT bool TestEngineModuleInit(const TestHost* host, TestDescriptor* out)
{
    if (host == nullptr || out == nullptr)
    {
        return false;
    }
    if (host->magic != kTestEngineMagic || host->abi_version != kTestEngineABIVersion ||
        host->struct_size != sizeof(TestHost))
    {
        return false;
    }
    s_shutdown_counter = host->shutdown_counter;
    *out = TestDescriptor{
        .magic = kTestEngineMagic,
        .abi_version = kTestEngineABIVersion,
        .struct_size = sizeof(TestDescriptor),
        .value = 42,
        .on_shutdown = &OnShutdown,
    };
    return true;
}
