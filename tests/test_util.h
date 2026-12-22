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
