#include "engine/runtime/dynamic_module.h"

#include "engine/core/fs/fs.h"
#include "engine/platform/os/os.h"

#include <atomic>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <format>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace runtime
{
namespace
{

std::atomic<std::uint64_t> s_shadow_seq{0U};

void RemoveShadowFileQuietly(const std::filesystem::path& path) noexcept
{
    if (path.empty())
    {
        return;
    }
    std::error_code ec;
    std::filesystem::remove(path, ec);
}

std::filesystem::path MakeShadowCopyPath(const std::filesystem::path& source_path,
                                         std::string_view shadow_subdir, std::uint64_t generation,
                                         std::string& error_out)
{
    std::error_code ec;
    const std::string_view subdir = shadow_subdir.empty() ? "module-reload" : shadow_subdir;
    const std::filesystem::path dir = std::filesystem::temp_directory_path(ec) / subdir;
    if (ec)
    {
        error_out = "failed to resolve temp directory for module shadow copy";
        return {};
    }
    std::filesystem::create_directories(dir, ec);
    if (ec)
    {
        error_out = std::format(R"(failed to create shadow copy directory "{}": {})",
                                core::fs::PathUTF8(dir), ec.message());
        return {};
    }
    const std::int64_t stamp = core::os::WallClockSecondsPlatform();
    const std::uint64_t seq = s_shadow_seq.fetch_add(1U, std::memory_order_relaxed);
    const std::string filename =
        std::format("{}.reload-{}-{}-{}{}", core::fs::PathUTF8(source_path.stem()), stamp,
                    generation, seq, core::fs::PathUTF8(source_path.extension()));
    return dir / filename;
}

} // namespace

DynamicLibrary::~DynamicLibrary()
{
    Close();
}

DynamicLibrary::DynamicLibrary(DynamicLibrary&& other) noexcept
    : m_handle(other.m_handle), m_ops(other.m_ops), m_path(std::move(other.m_path)),
      m_source_path(std::move(other.m_source_path)), m_is_shadow_copy(other.m_is_shadow_copy)
{
    other.m_handle = nullptr;
    other.m_ops = {};
    other.m_is_shadow_copy = false;
}

DynamicLibrary& DynamicLibrary::operator=(DynamicLibrary&& other) noexcept
{
    if (this != &other)
    {
        Close();
        m_handle = other.m_handle;
        m_ops = other.m_ops;
        m_path = std::move(other.m_path);
        m_source_path = std::move(other.m_source_path);
        m_is_shadow_copy = other.m_is_shadow_copy;
        other.m_handle = nullptr;
        other.m_ops = {};
        other.m_is_shadow_copy = false;
    }
    return *this;
}

void DynamicLibrary::Close() noexcept
{
    if (m_handle != nullptr && m_ops.close != nullptr)
    {
        m_ops.close(m_handle);
    }
    if (m_is_shadow_copy)
    {
        RemoveShadowFileQuietly(m_path);
    }
    m_handle = nullptr;
    m_ops = {};
    m_is_shadow_copy = false;
}

std::expected<DynamicLibrary, ModuleError>
DynamicLibrary::Open(const std::filesystem::path& module_path, const SharedLibraryOps& ops)
{
    if (module_path.empty() || ops.open == nullptr || ops.find_function == nullptr ||
        ops.close == nullptr)
    {
        return std::unexpected(ModuleError{
            .code = ModuleErrorCode::InvalidArgument,
            .message = module_path.empty() ? "module path is empty"
                                           : "shared library backend is not configured",
        });
    }
    std::string loader_error;
    void* const handle = ops.open(module_path, loader_error);
    if (handle == nullptr)
    {
        return std::unexpected(ModuleError{
            .code = ModuleErrorCode::OpenFailed,
            .message = std::format(R"(failed to load module "{}": {})",
                                   core::fs::PathUTF8(module_path), loader_error),
        });
    }
    DynamicLibrary lib;
    lib.m_handle = handle;
    lib.m_ops = ops;
    lib.m_path = module_path;
    lib.m_source_path = module_path;
    return lib;
}

std::expected<DynamicLibrary, ModuleError>
DynamicLibrary::OpenShadowCopy(const std::filesystem::path& source_path,
                               std::string_view shadow_subdir, const SharedLibraryOps& ops,
                               std::uint64_t generation)
{
    if (source_path.empty())
    {
        return std::unexpected(ModuleError{
            .code = ModuleErrorCode::InvalidArgument,
            .message = "module path is empty",
        });
    }
    std::string path_err;
    const std::filesystem::path shadow_path =
        MakeShadowCopyPath(source_path, shadow_subdir, generation, path_err);
    if (shadow_path.empty())
    {
        return std::unexpected(ModuleError{
            .code = ModuleErrorCode::OpenFailed,
            .message = std::move(path_err),
        });
    }
    std::error_code copy_ec;
    std::filesystem::copy_file(source_path, shadow_path,
                               std::filesystem::copy_options::overwrite_existing, copy_ec);
    if (copy_ec)
    {
        return std::unexpected(ModuleError{
            .code = ModuleErrorCode::OpenFailed,
            .message = std::format(R"(failed to load module "{}": {})",
                                   core::fs::PathUTF8(source_path), copy_ec.message()),
        });
    }
    auto lib = Open(shadow_path, ops);
    if (!lib)
    {
        RemoveShadowFileQuietly(shadow_path);
        return std::unexpected(std::move(lib.error()));
    }
    lib->m_source_path = source_path;
    lib->m_is_shadow_copy = true;
    return lib;
}

SharedLibraryOps::FunctionPtr DynamicLibrary::FindFunction(const char* symbol_name,
                                                           std::string& error_out) const
{
    if (m_handle == nullptr || m_ops.find_function == nullptr)
    {
        error_out = "library is not open";
        return nullptr;
    }
    return m_ops.find_function(m_handle, symbol_name, error_out);
}

} // namespace runtime
