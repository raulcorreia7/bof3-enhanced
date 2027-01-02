#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <ios>
#include <memory>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace test_util
{

[[nodiscard]] inline std::filesystem::path MakeTempDir(std::string_view prefix)
{
    static std::atomic<std::uint64_t> s_counter{0U};
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::uint64_t id = s_counter.fetch_add(1U, std::memory_order_relaxed);
    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() /
        (std::string(prefix) + "-" + std::to_string(stamp) + "-" + std::to_string(id));
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir, ec);
    return dir;
}

class ScopedTempDir
{
public:
    explicit ScopedTempDir(std::string_view prefix) : m_path(MakeTempDir(prefix)) {}

    ScopedTempDir(const ScopedTempDir&) = delete;
    ScopedTempDir& operator=(const ScopedTempDir&) = delete;

    ScopedTempDir(ScopedTempDir&& other) noexcept : m_path(std::move(other.m_path))
    {
        other.m_path.clear();
    }

    ScopedTempDir& operator=(ScopedTempDir&& other) noexcept
    {
        if (this != &other)
        {
            Cleanup();
            m_path = std::move(other.m_path);
            other.m_path.clear();
        }
        return *this;
    }

    ~ScopedTempDir() { Cleanup(); }

    [[nodiscard]] const std::filesystem::path& path() const noexcept { return m_path; }

    [[nodiscard]] operator const std::filesystem::path&() const noexcept { return m_path; }

private:
    void Cleanup() noexcept
    {
        if (!m_path.empty())
        {
            std::error_code ec;
            std::filesystem::remove_all(m_path, ec);
            m_path.clear();
        }
    }

    std::filesystem::path m_path;
};

[[nodiscard]] inline bool WriteText(const std::filesystem::path& path, std::string_view text)
{
    std::error_code ec;
    if (const auto parent = path.parent_path(); !parent.empty())
    {
        std::filesystem::create_directories(parent, ec);
        if (ec)
        {
            return false;
        }
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
    {
        return false;
    }
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    return out.good();
}

[[nodiscard]] inline std::string ReadText(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

template <typename T, typename... Args>
[[nodiscard]] inline std::unique_ptr<T> MakeOnHeap(Args&&... args)
{
    return std::make_unique<T>(std::forward<Args>(args)...);
}

} // namespace test_util

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
  #define BOF3_TEST_SANITIZER_ALLOCATOR 1
#elif defined(__has_feature)
  #define BOF3_TEST_SANITIZER_ALLOCATOR                                                            \
      (__has_feature(address_sanitizer) || __has_feature(thread_sanitizer))
#else
  #define BOF3_TEST_SANITIZER_ALLOCATOR 0
#endif

// Opt-in global allocation counter for steady-state zero-allocation test executables.
// Include <algorithm>, <atomic>, <cstddef>, <cstdlib>, <new>, and "engine/platform/os/os.h"
// (plus <malloc.h> on Windows) before invoking this macro in one TU per test binary.
#if BOF3_TEST_SANITIZER_ALLOCATOR
  #define BOF3_TEST_DEFINE_ALLOC_HOOKS()                                                           \
      extern "C" CORE_EXPORT void __sanitizer_malloc_hook(const volatile void*, std::size_t)       \
      {                                                                                            \
          bof3_test_alloc::Count();                                                                \
      }
#elif defined(_WIN32)
  #define BOF3_TEST_ALIGNED_ALLOC_IMPL(bytes, align) _aligned_malloc((bytes), (align))
  #define BOF3_TEST_ALIGNED_FREE_IMPL(ptr) _aligned_free(ptr)
  #define BOF3_TEST_DEFINE_ALLOC_HOOKS() BOF3_TEST_DEFINE_OPERATOR_NEW_DELETE()
#else
  #define BOF3_TEST_ALIGNED_ALLOC_IMPL(bytes, align)                                               \
      ((((bytes) + (align) - 1U) & ~((align) - 1U)) < (bytes)                                      \
           ? nullptr                                                                               \
           : std::aligned_alloc((align), ((bytes) + (align) - 1U) & ~((align) - 1U)))
  #define BOF3_TEST_ALIGNED_FREE_IMPL(ptr) std::free(ptr)
  #define BOF3_TEST_DEFINE_ALLOC_HOOKS() BOF3_TEST_DEFINE_OPERATOR_NEW_DELETE()
#endif

#define BOF3_TEST_DEFINE_OPERATOR_NEW_DELETE()                                                     \
    void* operator new(std::size_t size)                                                           \
    {                                                                                              \
        bof3_test_alloc::Count();                                                                  \
        void* const ptr = std::malloc(size == 0U ? 1U : size);                                     \
        if (ptr == nullptr)                                                                        \
        {                                                                                          \
            std::abort();                                                                          \
        }                                                                                          \
        return ptr;                                                                                \
    }                                                                                              \
    void* operator new[](std::size_t size)                                                         \
    {                                                                                              \
        return ::operator new(size);                                                               \
    }                                                                                              \
    void* operator new(std::size_t size, std::align_val_t align)                                   \
    {                                                                                              \
        bof3_test_alloc::Count();                                                                  \
        const std::size_t a =                                                                      \
            std::max(static_cast<std::size_t>(align), alignof(std::max_align_t));                  \
        const std::size_t bytes = size == 0U ? 1U : size;                                          \
        void* const ptr = BOF3_TEST_ALIGNED_ALLOC_IMPL(bytes, a);                                  \
        if (ptr == nullptr)                                                                        \
        {                                                                                          \
            std::abort();                                                                          \
        }                                                                                          \
        return ptr;                                                                                \
    }                                                                                              \
    void* operator new[](std::size_t size, std::align_val_t align)                                 \
    {                                                                                              \
        return ::operator new(size, align);                                                        \
    }                                                                                              \
    void operator delete(void* ptr) noexcept                                                       \
    {                                                                                              \
        std::free(ptr);                                                                            \
    }                                                                                              \
    void operator delete[](void* ptr) noexcept                                                     \
    {                                                                                              \
        std::free(ptr);                                                                            \
    }                                                                                              \
    void operator delete(void* ptr, std::size_t) noexcept                                          \
    {                                                                                              \
        ::operator delete(ptr);                                                                    \
    }                                                                                              \
    void operator delete[](void* ptr, std::size_t) noexcept                                        \
    {                                                                                              \
        ::operator delete[](ptr);                                                                  \
    }                                                                                              \
    void operator delete(void* ptr, std::align_val_t) noexcept                                     \
    {                                                                                              \
        BOF3_TEST_ALIGNED_FREE_IMPL(ptr);                                                          \
    }                                                                                              \
    void operator delete[](void* ptr, std::align_val_t align) noexcept                             \
    {                                                                                              \
        ::operator delete(ptr, align);                                                             \
    }                                                                                              \
    void operator delete(void* ptr, std::size_t, std::align_val_t align) noexcept                  \
    {                                                                                              \
        ::operator delete(ptr, align);                                                             \
    }                                                                                              \
    void operator delete[](void* ptr, std::size_t, std::align_val_t align) noexcept                \
    {                                                                                              \
        ::operator delete[](ptr, align);                                                           \
    }

#define BOF3_TEST_DEFINE_ALLOC_COUNTER()                                                           \
    namespace bof3_test_alloc                                                                      \
    {                                                                                              \
    inline std::atomic<bool> g_enabled{false};                                                     \
    inline std::atomic<std::size_t> g_count{0U};                                                   \
    inline void Count() noexcept                                                                   \
    {                                                                                              \
        if (g_enabled.load(std::memory_order_relaxed))                                             \
        {                                                                                          \
            g_count.fetch_add(1U, std::memory_order_relaxed);                                      \
        }                                                                                          \
    }                                                                                              \
    }                                                                                              \
    BOF3_TEST_DEFINE_ALLOC_HOOKS()
