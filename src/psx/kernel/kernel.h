#pragma once

#include <array>
#include <cstdint>
#include <optional>

namespace psx
{
struct ExecHeader
{
    std::uint32_t key[2];
    std::uint32_t text;
    std::uint32_t data;
    std::uint32_t pc0;
    std::uint32_t gp0;
    std::uint32_t t_addr;
    std::uint32_t t_size;
    std::uint32_t d_addr;
    std::uint32_t d_size;
    std::uint32_t b_addr;
    std::uint32_t b_size;
};

using ProgramRunner = std::int32_t (*)(const ExecHeader& header);

void SetProgramRunner(ProgramRunner runner);

bool StartGame(void (*entry)());

void ShutdownKernel();

bool ResumeGame();

void YieldAtVSync();
void YieldOneVBlank();

[[nodiscard]] bool IsInGameFiber() noexcept;

void SetResumeSite(std::uint8_t site) noexcept;

[[nodiscard]] int ActiveThreadIndex();

using ResumeSites = std::array<std::uint8_t, 8>;
inline constexpr ResumeSites kGameLoopSites{1, 7};

// A suspended main thread and every open worker must have published an audited site.
[[nodiscard]] std::optional<ResumeSites> CurrentResumeSites() noexcept;
[[nodiscard]] bool ValidResumeSites(const ResumeSites& sites) noexcept;
[[nodiscard]] bool IsGameLoopSites(const ResumeSites& sites) noexcept;
using WorkerEntry = std::int32_t (*)();
[[nodiscard]] bool CanResume(const ResumeSites& saved, WorkerEntry game_loop = nullptr) noexcept;

[[nodiscard]] bool RestoreWorkers(const ResumeSites& saved, WorkerEntry game_loop);
void RetireUnsavedWorkers(const ResumeSites& saved) noexcept;

}
