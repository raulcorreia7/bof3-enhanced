#pragma once

#include "console/gpu/video.h"

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

struct SDL_Window;

namespace classic_host
{

struct PresentRect
{
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;

    [[nodiscard]] constexpr bool operator==(const PresentRect&) const noexcept = default;
};

struct PresentLayout
{
    PresentRect src{};
    PresentRect dst{};

    [[nodiscard]] constexpr bool operator==(const PresentLayout&) const noexcept = default;
};

[[nodiscard]] PresentLayout ComputePresentLayout(int win_w, int win_h, PresentRect full_src,
                                                 float display_aspect) noexcept;
[[nodiscard]] float ConsoleDisplayAspect(int disp_horiz, int disp_v_lines, bool is_pal) noexcept;

void PresentDisplay(bool flush_pending = true);
[[nodiscard]] psx::FrameInfo GetFrameInfo();
[[nodiscard]] bool IsDriverVsyncActive() noexcept;
void ResetGpuForSoftReset();
[[nodiscard]] bool ReadCanonicalVram16(std::span<std::uint8_t> vram_out);

class IHostVideo : public psx::IVideo
{
public:
    virtual void Present(bool flush_pending) = 0;
};

[[nodiscard]] IHostVideo& HostVideo() noexcept;
[[nodiscard]] std::unique_ptr<IHostVideo> CreateSoftwareVideo(SDL_Window* window);

class CSDL3Video final : public IHostVideo
{
public:
    void Present(bool flush_pending = true) override;

    [[nodiscard]] std::uint64_t PresentCount() const noexcept { return m_presents; }

    void Reset() override;
    void HardReset() override;
    void DisplayEnable(bool on) override;
    void DisplayArea(unsigned int x, unsigned int y) override;
    void DisplayHorizontalRange(unsigned int start, unsigned int end) override;
    void DisplayVerticalRange(unsigned int start, unsigned int end) override;
    void SetDisplayMode(const psx::VideoDisplayMode& mode) override;
    void SetTexpageMode(const psx::VideoTexpageMode& mode) override;
    void SetTextureWindow(unsigned int mask_x, unsigned int mask_y, unsigned int off_x,
                          unsigned int off_y) override;
    void SetAreaStart(int x, int y) override;
    void SetAreaEnd(int x, int y) override;
    void SetOffset(int x, int y) override;
    void SetMask(int set_mask, int check_mask) override;
    void ClearImage(const psx::VideoRect& rect, std::uint8_t r, std::uint8_t g,
                    std::uint8_t b) override;
    void LoadImage(const psx::VideoRect& rect, const std::uint32_t* pixels) override;
    void StoreImage(const psx::VideoRect& rect, std::uint32_t* pixels) override;
    void MoveImage(const psx::VideoRect& rect, unsigned int dst_x, unsigned int dst_y) override;
    int PushPrim(const std::uint32_t* packets, int max_len) override;
    void FlushBuffer() override;
    int ExequeSync() override;

    [[nodiscard]] psx::FrameInfo GetFrameInfo() const override;

    [[nodiscard]] bool CaptureSnapshot(std::vector<std::uint8_t>&,
                                       std::vector<std::uint8_t>&) override
    {
        return false;
    }

    [[nodiscard]] bool RestoreSnapshot(std::span<const std::uint8_t>,
                                       std::span<const std::uint8_t>) override
    {
        return false;
    }

private:
    std::uint64_t m_presents = 0;
};

[[nodiscard]] CSDL3Video& DefaultVideo() noexcept;

}
