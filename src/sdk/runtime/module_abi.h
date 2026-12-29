#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace runtime
{

/// Pure C/POD non-owning UTF-8 string slice for cross-DSO ABI calls.
struct AbiStringSlice
{
    const char* data = nullptr;
    std::size_t size = 0U;

    [[nodiscard]] constexpr std::string_view AsStringView() const noexcept
    {
        return (data != nullptr && size > 0U) ? std::string_view(data, size) : std::string_view{};
    }

    [[nodiscard]] static constexpr AbiStringSlice FromStringView(std::string_view sv) noexcept
    {
        return {.data = sv.data(), .size = sv.size()};
    }
};

/// Pure C/POD non-owning contiguous span with fixed cross-compiler layout ({ptr, count}).
template <typename T> struct AbiSpan
{
    T* ptr = nullptr;
    std::size_t count = 0U;

    constexpr AbiSpan() noexcept = default;

    constexpr AbiSpan(T* p, std::size_t n) noexcept : ptr(p), count(n) {}

    constexpr AbiSpan(std::span<T> s) noexcept : ptr(s.data()), count(s.size()) {}

    template <typename Range>
        requires(std::is_convertible_v<Range&, std::span<T>> &&
                 !std::is_same_v<std::remove_cvref_t<Range>, AbiSpan>)
    constexpr AbiSpan(Range& r) noexcept : AbiSpan(std::span<T>(r))
    {
    }

    template <typename Range>
        requires(std::is_convertible_v<const Range&, std::span<T>> &&
                 !std::is_same_v<std::remove_cvref_t<Range>, AbiSpan>)
    constexpr AbiSpan(const Range& r) noexcept : AbiSpan(std::span<T>(r))
    {
    }

    [[nodiscard]] constexpr T* data() const noexcept { return ptr; }

    [[nodiscard]] constexpr std::size_t size() const noexcept { return count; }

    [[nodiscard]] constexpr bool empty() const noexcept { return count == 0U; }

    [[nodiscard]] constexpr T* begin() const noexcept { return ptr; }

    [[nodiscard]] constexpr T* end() const noexcept
    {
        return ptr != nullptr ? ptr + count : nullptr;
    }

    [[nodiscard]] constexpr T& front() const noexcept { return ptr[0]; }

    [[nodiscard]] constexpr T& operator[](std::size_t idx) const noexcept { return ptr[idx]; }

    [[nodiscard]] constexpr operator std::span<T>() const noexcept { return {ptr, count}; }
};

/// Caller-owned output writer callback avoiding cross-DSO heap allocations or frees.
using AbiWriteFn = bool (*)(void* user, const void* data, std::size_t size) noexcept;

/// Explicit free callback for callee-allocated buffers when streaming sinks are not used.
using AbiFreeFn = void (*)(void* user, void* ptr) noexcept;

/// Pure C/POD caller-owned byte sink passed across DSO boundaries.
struct AbiBufferSink
{
    void* user = nullptr;
    AbiWriteFn write = nullptr;

    [[nodiscard]] bool Write(const void* data, std::size_t size) const noexcept
    {
        if (write == nullptr)
        {
            return false;
        }
        return write(user, data, size);
    }

    [[nodiscard]] bool WriteString(std::string_view text) const noexcept
    {
        return Write(text.data(), text.size());
    }
};

/// Pure C/POD callee-owned buffer paired with its explicit deallocator.
struct AbiOwnedBuffer
{
    void* data = nullptr;
    std::size_t size = 0U;
    void* user = nullptr;
    AbiFreeFn free_fn = nullptr;

    void Release() noexcept
    {
        if (data != nullptr && free_fn != nullptr)
        {
            free_fn(user, data);
        }
        data = nullptr;
        size = 0U;
        user = nullptr;
        free_fn = nullptr;
    }
};

/// Builds a caller-side AbiBufferSink that assigns bytes into a caller-owned std::string.
[[nodiscard]] inline AbiBufferSink MakeStringSink(std::string& out) noexcept
{
    return AbiBufferSink{
        .user = &out,
        .write = [](void* user, const void* data, std::size_t size) noexcept -> bool
        {
            auto* dst = static_cast<std::string*>(user);
            if (dst == nullptr || (size > 0U && data == nullptr))
            {
                return false;
            }
            if (size == 0U)
            {
                dst->clear();
                return true;
            }
            dst->assign(static_cast<const char*>(data), size);
            return true;
        },
    };
}

/// Builds a caller-side AbiBufferSink that assigns bytes into a caller-owned std::vector<uint8_t>.
[[nodiscard]] inline AbiBufferSink MakeByteVectorSink(std::vector<std::uint8_t>& out) noexcept
{
    return AbiBufferSink{
        .user = &out,
        .write = [](void* user, const void* data, std::size_t size) noexcept -> bool
        {
            auto* dst = static_cast<std::vector<std::uint8_t>*>(user);
            if (dst == nullptr || (size > 0U && data == nullptr))
            {
                return false;
            }
            if (size == 0U)
            {
                dst->clear();
                return true;
            }
            const auto* bytes = static_cast<const std::uint8_t*>(data);
            dst->assign(bytes, bytes + size);
            return true;
        },
    };
}

struct SharedLibraryOps
{
    using FunctionPtr = void (*)();

    void* (*open)(const std::filesystem::path& path, std::string& error_out) = nullptr;
    FunctionPtr (*find_function)(void* handle, const char* symbol_name,
                                 std::string& error_out) = nullptr;
    void (*close)(void* handle) noexcept = nullptr;
};

enum class ModuleErrorCode : std::uint8_t
{
    InvalidArgument = 0U,
    OpenFailed,
    MissingEntrySymbol,
    HostABIRejected,
    MagicMismatch,
    ABIVersionMismatch,
    EditionMismatch,
    StructSizeMismatch,
    InvalidDescriptor,
    InitFailed,
};

[[nodiscard]] constexpr std::string_view ModuleErrorCodeName(ModuleErrorCode code) noexcept
{
    switch (code)
    {
    case ModuleErrorCode::InvalidArgument:
        return "invalid_argument";
    case ModuleErrorCode::OpenFailed:
        return "open_failed";
    case ModuleErrorCode::MissingEntrySymbol:
        return "missing_entry_symbol";
    case ModuleErrorCode::HostABIRejected:
        return "host_abi_rejected";
    case ModuleErrorCode::MagicMismatch:
        return "magic_mismatch";
    case ModuleErrorCode::ABIVersionMismatch:
        return "abi_version_mismatch";
    case ModuleErrorCode::EditionMismatch:
        return "edition_mismatch";
    case ModuleErrorCode::StructSizeMismatch:
        return "struct_size_mismatch";
    case ModuleErrorCode::InvalidDescriptor:
        return "invalid_descriptor";
    case ModuleErrorCode::InitFailed:
        return "init_failed";
    }
    return "unknown";
}

struct ModuleError
{
    ModuleErrorCode code = ModuleErrorCode::InvalidArgument;
    std::string message;
};

struct ModuleAbiHeader
{
    std::uint32_t magic = 0U;
    std::uint32_t abi_version = 0U;
    std::size_t struct_size = 0U;
};

static_assert(std::is_standard_layout_v<AbiStringSlice> &&
              std::is_trivially_copyable_v<AbiStringSlice>);
static_assert(std::is_standard_layout_v<AbiSpan<const std::uint8_t>> &&
              std::is_trivially_copyable_v<AbiSpan<const std::uint8_t>>);
static_assert(std::is_standard_layout_v<AbiBufferSink> &&
              std::is_trivially_copyable_v<AbiBufferSink>);
static_assert(std::is_standard_layout_v<AbiOwnedBuffer> &&
              std::is_trivially_copyable_v<AbiOwnedBuffer>);
static_assert(std::is_standard_layout_v<ModuleAbiHeader> &&
              std::is_trivially_copyable_v<ModuleAbiHeader>);

} // namespace runtime
