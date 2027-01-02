#include "doctest.h"
#include "engine/dev/hot_reload.h"
#include "engine/platform/window/shared_library.h"
#include "engine/runtime/dynamic_module.h"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#if defined(__linux__)
  #include <link.h>
#endif
#include <string>

#ifndef TEST_VALID_ENGINE_MODULE_PATH
  #define TEST_VALID_ENGINE_MODULE_PATH ""
#endif
#ifndef TEST_BAD_ABI_ENGINE_MODULE_PATH
  #define TEST_BAD_ABI_ENGINE_MODULE_PATH ""
#endif

namespace
{

constexpr std::uint32_t kTestEngineMagic = 0x54454D44U;
constexpr std::uint32_t kTestEngineABIVersion = 1U;

struct TestHost
{
    std::uint32_t magic = kTestEngineMagic;
    std::uint32_t abi_version = kTestEngineABIVersion;
    std::size_t struct_size = sizeof(TestHost);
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

std::expected<void, runtime::ModuleError>
ValidateTestDescriptor(const std::filesystem::path&, const TestHost&, const TestDescriptor& desc)
{
    if (desc.magic != kTestEngineMagic)
    {
        return std::unexpected(runtime::ModuleError{
            .code = runtime::ModuleErrorCode::MagicMismatch,
            .message = "magic mismatch",
        });
    }
    if (desc.abi_version != kTestEngineABIVersion)
    {
        return std::unexpected(runtime::ModuleError{
            .code = runtime::ModuleErrorCode::ABIVersionMismatch,
            .message = "abi version mismatch",
        });
    }
    if (desc.struct_size != sizeof(TestDescriptor))
    {
        return std::unexpected(runtime::ModuleError{
            .code = runtime::ModuleErrorCode::StructSizeMismatch,
            .message = "struct size mismatch",
        });
    }
    return {};
}

runtime::SharedLibraryOps PlatformOps()
{
    return {
        .open = &platform::OpenSharedLibrary,
        .find_function = &platform::FindSharedLibraryFunction,
        .close = &platform::CloseSharedLibrary,
    };
}

} // namespace

TEST_CASE("DynamicModuleSlot supports static fallback")
{
    const TestDescriptor static_desc{
        .magic = kTestEngineMagic,
        .abi_version = kTestEngineABIVersion,
        .struct_size = sizeof(TestDescriptor),
        .value = 7,
        .on_shutdown = nullptr,
    };
    auto slot = runtime::DynamicModuleSlot<TestHost, TestDescriptor>::CreateStatic(static_desc);
    CHECK(slot != nullptr);
    if (!slot)
    {
        return;
    }
    CHECK_FALSE(slot->IsDynamic());
    CHECK(slot->Generation() == 1U);
    CHECK(slot->Active().value == 7);
    std::string err;
    CHECK_FALSE(slot->TryReload(err));
    CHECK_FALSE(err.empty());
}

TEST_CASE("DynamicModuleSlot loads shadow copies, reloads across generations, and cleans up")
{
    const std::filesystem::path valid_path(TEST_VALID_ENGINE_MODULE_PATH);
    CHECK_FALSE(valid_path.empty());

    int shutdowns = 0;
    const TestHost host{.shutdown_counter = &shutdowns};
    std::string err;
    auto slot = runtime::DynamicModuleSlot<TestHost, TestDescriptor>::Create(
        valid_path, "test-engine-reload", "TestEngineModuleInit", host, PlatformOps(),
        &ValidateTestDescriptor, err, true);
    CHECK(slot != nullptr);
    if (!slot)
    {
        return;
    }
    CHECK(slot->IsDynamic());
    CHECK(slot->Generation() == 1U);
    CHECK(slot->Active().value == 42);
    const std::filesystem::path shadow1 = slot->Path();
    CHECK(std::filesystem::exists(shadow1));

    auto candidate = slot->LoadReloadCandidate(err);
    CHECK(candidate != nullptr);
    if (!candidate)
    {
        return;
    }
    auto previous = slot->SwapActive(std::move(candidate));
    const auto discarded = slot->Path();
    CHECK(discarded != shadow1);
    slot->Rollback(std::move(previous));
    CHECK(slot->Path() == shadow1);
    CHECK(slot->Generation() == 1U);
    CHECK(slot->Active().value == 42);
    CHECK_FALSE(std::filesystem::exists(discarded));
#if defined(__linux__)
    const auto mapped = [](const std::filesystem::path& path)
    {
        auto filename = path.string();
        return dl_iterate_phdr(
                   [](dl_phdr_info* info, std::size_t, void* data)
                   {
                       return static_cast<int>(*static_cast<std::string*>(data) == info->dlpi_name);
                   },
                   &filename) != 0;
    };
    CHECK(mapped(shadow1));
    CHECK_FALSE(mapped(discarded));
#endif
    CHECK(shutdowns == 1);
    CHECK(slot->TryReload(err));
    CHECK(slot->Generation() == 2U);
    CHECK(slot->Active().value == 42);
    CHECK(shutdowns == 2);
    CHECK_FALSE(std::filesystem::exists(shadow1));

    const std::filesystem::path shadow2 = slot->Path();
    CHECK(std::filesystem::exists(shadow2));
    slot.reset();
    CHECK(shutdowns == 3);
    CHECK_FALSE(std::filesystem::exists(shadow2));
}

TEST_CASE("DynamicModuleSlot rejects bad ABI modules without breaking active slot")
{
    const std::filesystem::path bad_path(TEST_BAD_ABI_ENGINE_MODULE_PATH);
    CHECK_FALSE(bad_path.empty());

    std::string err;
    auto bad = runtime::DynamicModuleSlot<TestHost, TestDescriptor>::Create(
        bad_path, "test-engine-reload", "TestEngineModuleInit", TestHost{}, PlatformOps(),
        &ValidateTestDescriptor, err, true);
    CHECK(bad == nullptr);
    CHECK(err == "magic mismatch");
}

TEST_CASE("HotReloadManager parses and dispatches ui and upscaler module categories")
{
    CHECK(runtime::ParseReloadCategory("ui") == runtime::ReloadCategory::UIModule);
    CHECK(runtime::ParseReloadCategory("overlay") == runtime::ReloadCategory::UIModule);
    CHECK(runtime::ParseReloadCategory("upscaler") == runtime::ReloadCategory::UpscalerModule);
    CHECK(runtime::ParseReloadCategory("tex_upscale") == runtime::ReloadCategory::UpscalerModule);
    CHECK(runtime::ReloadCategoryName(runtime::ReloadCategory::UIModule) == "ui");
    CHECK(runtime::ReloadCategoryName(runtime::ReloadCategory::UpscalerModule) == "upscaler");

    auto mgr = runtime::CreateHotReloadManager();
    int ui_hits = 0;
    int upscaler_hits = 0;
    mgr->RegisterHandler(runtime::ReloadCategory::UIModule,
                         [&]() -> runtime::ReloadOutcome
                         {
                             ++ui_hits;
                             return {true, "ui ok"};
                         });
    mgr->RegisterHandler(runtime::ReloadCategory::UpscalerModule,
                         [&]() -> runtime::ReloadOutcome
                         {
                             ++upscaler_hits;
                             return {true, "upscaler ok"};
                         });
    const auto ui_ev = mgr->Reload(runtime::ReloadCategory::UIModule, 100U);
    const auto up_ev = mgr->Reload(runtime::ReloadCategory::UpscalerModule, 200U);
    CHECK(ui_ev.ok);
    CHECK(up_ev.ok);
    CHECK(ui_hits == 1);
    CHECK(upscaler_hits == 1);
}
