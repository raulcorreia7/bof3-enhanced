#include "spu_log.h"

#include "compat/psx/spu/audio.h"
#include "engine/core/fs/fs.h"
#include "engine/core/log/log.h"

#include <cstdint>
#include <cstdio>
#include <filesystem>

namespace runtime
{
namespace
{
constexpr unsigned kSPUFifoReg = 0x1A8U;
}

SPULogger::~SPULogger()
{
    Close();
}

void SPULogger::OnSPUWrite(std::uint32_t reg_offset, std::uint16_t value, void* user)
{
    auto* self = static_cast<SPULogger*>(user);
    if (self != nullptr && self->m_log && reg_offset != kSPUFifoReg)
    {
        std::fprintf(self->m_log.get(), "%llu %03x %04x\n",
                     static_cast<unsigned long long>(self->m_vblank), reg_offset,
                     static_cast<unsigned>(value));
    }
}

bool SPULogger::Open(const std::filesystem::path& file)
{
    Close();
    m_log = core::fs::OpenFile(file, "w");
    if (!m_log)
    {
        core::Log::Error("audio", "cannot write the SPU log \"{}\"", file.string());
        return false;
    }
    m_vblank = 0;
    psx::SetSPUWriteObserver(&SPULogger::OnSPUWrite, this);
    return true;
}

void SPULogger::Close()
{
    if (m_log)
    {
        psx::SetSPUWriteObserver(nullptr, nullptr);
        m_log.reset();
    }
}

}
