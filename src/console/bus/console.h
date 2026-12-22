#pragma once

#include "console/bus/arena.h"
#include "console/cdrom/cd.h"
#include "console/cdrom/cd_xa.h"
#include "console/kernel/vsync.h"
#include "console/memcard.h"
#include "console/spu/spu.h"

namespace psx
{

struct Console
{
    Console();

    void Init();
    void SoftReset();
    void Shutdown();

    SPU spu{};
    XaDecoder xa{};
    CdDrive cd{};
    MemoryCards memcards{};
    EventKernel events{};
    MemoryArenas arenas{};
};

[[nodiscard]] bool HasActiveConsole() noexcept;
[[nodiscard]] Console* ActiveConsole();
Console* SetActiveConsole(Console* console) noexcept;

}
