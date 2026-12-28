#pragma once

#include "engine/core/memory/raii.h"

#include <cstdint>
#include <filesystem>

namespace runtime
{

class SPULogger
{
public:
    SPULogger() = default;
    ~SPULogger();

    SPULogger(const SPULogger&) = delete;
    SPULogger& operator=(const SPULogger&) = delete;

    bool Open(const std::filesystem::path& file);

    void Advance() noexcept { ++m_vblank; }

    void Close();

private:
    static void OnSPUWrite(std::uint32_t reg_offset, std::uint16_t value, void* user);

    core::memory::UniqueFile m_log;
    std::uint64_t m_vblank = 0;
};

}
