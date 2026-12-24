#pragma once

#include <filesystem>
#include <string>

namespace runtime
{
class ISimSetup
{
public:
    ISimSetup() = default;
    virtual ~ISimSetup() = default;

    ISimSetup(const ISimSetup&) = delete;
    ISimSetup& operator=(const ISimSetup&) = delete;
    ISimSetup(ISimSetup&&) = delete;
    ISimSetup& operator=(ISimSetup&&) = delete;

    virtual bool Load(const std::filesystem::path& path, std::string& error) = 0;
    [[nodiscard]] virtual bool Active() const noexcept = 0;
    virtual bool Apply() = 0;
};
} // namespace runtime
