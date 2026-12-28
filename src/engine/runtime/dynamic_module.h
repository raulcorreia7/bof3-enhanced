#pragma once

#include "sdk/runtime/module_abi.h"

#include <cstdint>
#include <expected>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

namespace runtime
{

class DynamicLibrary
{
public:
    DynamicLibrary() = default;
    ~DynamicLibrary();

    DynamicLibrary(const DynamicLibrary&) = delete;
    DynamicLibrary& operator=(const DynamicLibrary&) = delete;

    DynamicLibrary(DynamicLibrary&& other) noexcept;
    DynamicLibrary& operator=(DynamicLibrary&& other) noexcept;

    [[nodiscard]] static std::expected<DynamicLibrary, ModuleError>
    Open(const std::filesystem::path& module_path, const SharedLibraryOps& ops);

    [[nodiscard]] static std::expected<DynamicLibrary, ModuleError>
    OpenShadowCopy(const std::filesystem::path& source_path, std::string_view shadow_subdir,
                   const SharedLibraryOps& ops, std::uint64_t generation = 0U);

    [[nodiscard]] SharedLibraryOps::FunctionPtr FindFunction(const char* symbol_name,
                                                             std::string& error_out) const;

    template <typename Fn>
    [[nodiscard]] Fn FindSymbol(const char* symbol_name, std::string& error_out) const
    {
        return reinterpret_cast<Fn>(FindFunction(symbol_name, error_out));
    }

    void Close() noexcept;

    [[nodiscard]] bool IsOpen() const noexcept { return m_handle != nullptr; }

    [[nodiscard]] bool IsShadowCopy() const noexcept { return m_is_shadow_copy; }

    [[nodiscard]] const std::filesystem::path& Path() const noexcept { return m_path; }

    [[nodiscard]] const std::filesystem::path& SourcePath() const noexcept { return m_source_path; }

private:
    void* m_handle = nullptr;
    SharedLibraryOps m_ops{};
    std::filesystem::path m_path;
    std::filesystem::path m_source_path;
    bool m_is_shadow_copy = false;
};

template <typename DescriptorT> struct LoadedDynamicModule
{
    DynamicLibrary library;
    DescriptorT descriptor{};
    bool is_static = false;

    LoadedDynamicModule() = default;

    ~LoadedDynamicModule()
    {
        if (!is_static && library.IsOpen() && descriptor.on_shutdown != nullptr)
        {
            descriptor.on_shutdown();
        }
    }

    LoadedDynamicModule(const LoadedDynamicModule&) = delete;
    LoadedDynamicModule& operator=(const LoadedDynamicModule&) = delete;

    LoadedDynamicModule(LoadedDynamicModule&& other) noexcept
        : library(std::move(other.library)), descriptor(other.descriptor),
          is_static(other.is_static)
    {
        other.descriptor = {};
        other.is_static = false;
    }

    LoadedDynamicModule& operator=(LoadedDynamicModule&& other) noexcept
    {
        if (this != &other)
        {
            if (!is_static && library.IsOpen() && descriptor.on_shutdown != nullptr)
            {
                descriptor.on_shutdown();
            }
            library = std::move(other.library);
            descriptor = other.descriptor;
            is_static = other.is_static;
            other.descriptor = {};
            other.is_static = false;
        }
        return *this;
    }
};

template <typename HostT, typename DescriptorT> class DynamicModuleSlot
{
public:
    using EntryFn = bool (*)(const HostT* host, DescriptorT* out);
    using ValidatorFn = std::function<std::expected<void, ModuleError>(
        const std::filesystem::path&, const HostT&, const DescriptorT&)>;
    using Loaded = LoadedDynamicModule<DescriptorT>;

    [[nodiscard]] static std::unique_ptr<DynamicModuleSlot>
    CreateStatic(DescriptorT descriptor) noexcept
    {
        auto active = std::make_unique<Loaded>();
        active->descriptor = descriptor;
        active->is_static = true;
        return std::unique_ptr<DynamicModuleSlot>(
            new DynamicModuleSlot({}, {}, {}, {}, {}, std::move(active), 1U, false));
    }

    [[nodiscard]] static std::unique_ptr<DynamicModuleSlot>
    Create(std::filesystem::path source_path, std::string shadow_subdir, std::string entry_symbol,
           HostT host, SharedLibraryOps ops, ValidatorFn validator, std::string& error_out,
           bool shadow_copy = false)
    {
        constexpr std::uint64_t kInitialGeneration = 1U;
        auto loaded = LoadImpl(source_path, shadow_subdir, entry_symbol, host, ops, validator,
                               shadow_copy, kInitialGeneration);
        if (!loaded)
        {
            error_out = std::move(loaded.error().message);
            return nullptr;
        }
        error_out.clear();
        auto active = std::make_unique<Loaded>(std::move(*loaded));
        return std::unique_ptr<DynamicModuleSlot>(new DynamicModuleSlot(
            std::move(source_path), std::move(shadow_subdir), std::move(entry_symbol),
            std::move(host), ops, std::move(validator), std::move(active), kInitialGeneration,
            true));
    }

    [[nodiscard]] const DescriptorT& Active() const noexcept { return m_active->descriptor; }

    [[nodiscard]] const Loaded* ActiveModule() const noexcept { return m_active.get(); }

    [[nodiscard]] const std::filesystem::path& Path() const noexcept
    {
        return m_active->library.Path();
    }

    [[nodiscard]] const std::filesystem::path& SourcePath() const noexcept { return m_source_path; }

    [[nodiscard]] std::uint64_t Generation() const noexcept { return m_generation; }

    [[nodiscard]] bool IsDynamic() const noexcept { return m_is_dynamic; }

    [[nodiscard]] std::unique_ptr<Loaded> LoadReloadCandidate(std::string& error_out) const
    {
        if (!m_is_dynamic)
        {
            error_out = "module is statically linked";
            return nullptr;
        }
        auto loaded = LoadImpl(m_source_path, m_shadow_subdir, m_entry_symbol, m_host, m_ops,
                               m_validator, true, m_generation + 1U);
        if (!loaded)
        {
            error_out = std::move(loaded.error().message);
            return nullptr;
        }
        error_out.clear();
        return std::make_unique<Loaded>(std::move(*loaded));
    }

    [[nodiscard]] std::unique_ptr<Loaded> SwapActive(std::unique_ptr<Loaded> next) noexcept
    {
        if (!next)
        {
            return nullptr;
        }
        std::unique_ptr<Loaded> previous = std::move(m_active);
        m_active = std::move(next);
        ++m_generation;
        return previous;
    }

    void Rollback(std::unique_ptr<Loaded> previous) noexcept
    {
        if (!previous)
        {
            return;
        }
        m_active = std::move(previous);
        if (m_generation > 1U)
        {
            --m_generation;
        }
    }

    [[nodiscard]] bool TryReload(std::string& error_out)
    {
        std::unique_ptr<Loaded> next = LoadReloadCandidate(error_out);
        if (!next)
        {
            return false;
        }
        (void)SwapActive(std::move(next));
        return true;
    }

private:
    DynamicModuleSlot(std::filesystem::path source_path, std::string shadow_subdir,
                      std::string entry_symbol, HostT host, SharedLibraryOps ops,
                      std::unique_ptr<Loaded> initial, std::uint64_t generation,
                      bool is_dynamic) noexcept
        : m_source_path(std::move(source_path)), m_shadow_subdir(std::move(shadow_subdir)),
          m_entry_symbol(std::move(entry_symbol)), m_host(std::move(host)), m_ops(ops),
          m_active(std::move(initial)), m_generation(generation), m_is_dynamic(is_dynamic)
    {
    }

    DynamicModuleSlot(std::filesystem::path source_path, std::string shadow_subdir,
                      std::string entry_symbol, HostT host, SharedLibraryOps ops,
                      ValidatorFn validator, std::unique_ptr<Loaded> initial,
                      std::uint64_t generation, bool is_dynamic) noexcept
        : m_source_path(std::move(source_path)), m_shadow_subdir(std::move(shadow_subdir)),
          m_entry_symbol(std::move(entry_symbol)), m_host(std::move(host)), m_ops(ops),
          m_validator(std::move(validator)), m_active(std::move(initial)), m_generation(generation),
          m_is_dynamic(is_dynamic)
    {
    }

    [[nodiscard]] static std::expected<Loaded, ModuleError>
    LoadImpl(const std::filesystem::path& source_path, std::string_view shadow_subdir,
             const std::string& entry_symbol, const HostT& host, const SharedLibraryOps& ops,
             const ValidatorFn& validator, bool shadow_copy, std::uint64_t generation)
    {
        auto lib = shadow_copy
                       ? DynamicLibrary::OpenShadowCopy(source_path, shadow_subdir, ops, generation)
                       : DynamicLibrary::Open(source_path, ops);
        if (!lib)
        {
            return std::unexpected(std::move(lib.error()));
        }
        std::string sym_err;
        const auto entry_fn = lib->FindSymbol<EntryFn>(entry_symbol.c_str(), sym_err);
        if (entry_fn == nullptr)
        {
            return std::unexpected(ModuleError{
                .code = ModuleErrorCode::MissingEntrySymbol,
                .message = "module \"" + source_path.string() + "\" is missing entry symbol \"" +
                           entry_symbol + "\": " + sym_err,
            });
        }
        DescriptorT descriptor{};
        if (!entry_fn(&host, &descriptor))
        {
            return std::unexpected(ModuleError{
                .code = ModuleErrorCode::HostABIRejected,
                .message = "module \"" + source_path.string() + "\" rejected host ABI",
            });
        }
        if (validator)
        {
            auto valid = validator(lib->Path(), host, descriptor);
            if (!valid)
            {
                return std::unexpected(std::move(valid.error()));
            }
        }
        Loaded loaded;
        loaded.library = std::move(*lib);
        loaded.descriptor = descriptor;
        loaded.is_static = false;
        return loaded;
    }

    std::filesystem::path m_source_path;
    std::string m_shadow_subdir;
    std::string m_entry_symbol;
    HostT m_host{};
    SharedLibraryOps m_ops{};
    ValidatorFn m_validator;
    std::unique_ptr<Loaded> m_active;
    std::uint64_t m_generation = 0U;
    bool m_is_dynamic = false;
};

} // namespace runtime
