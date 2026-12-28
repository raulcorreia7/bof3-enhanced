#pragma once

#include "compat/psx/gpu/scene.h"
#include "compat/psx/gpu/video.h"
#include "engine/platform/video/video.h"

#include <cstdint>
#include <span>
#include <vector>

namespace platform::gfx
{

// Minimal headless video backend with zero SDL3/GPU hardware dependency.
class NullHostVideo final : public IHostVideo
{
public:
    void Present(bool /*flush_pending*/ = true) override { ++m_presents; }

    void Reset() override { ++m_resets; }

    void HardReset() override { ++m_resets; }

    void DisplayEnable(bool on) override { m_display_enabled = on; }

    void DisplayArea(unsigned int /*x*/, unsigned int /*y*/) override {}

    void DisplayHorizontalRange(unsigned int /*start*/, unsigned int /*end*/) override {}

    void DisplayVerticalRange(unsigned int /*start*/, unsigned int /*end*/) override {}

    void SetDisplayMode(const psx::VideoDisplayMode& /*mode*/) override {}

    void SetTexpageMode(const psx::VideoTexpageMode& /*mode*/) override {}

    void SetTextureWindow(unsigned int /*mask_x*/, unsigned int /*mask_y*/, unsigned int /*off_x*/,
                          unsigned int /*off_y*/) override
    {
    }

    void SetSceneLayer(psx::SceneLayer /*layer*/, FieldEnvironment /*environment*/) override {}

    void SetDrawBucket(psx::DrawBucket /*bucket*/) override {}

    void CaptureScene(std::vector<std::uint8_t>& out) override { out.clear(); }

    void RestoreScene(std::span<const std::uint8_t> /*data*/) override {}

    void SetViewportClip(bool /*enabled*/) override {}

    void SetAreaStart(int /*x*/, int /*y*/) override {}

    void SetAreaEnd(int /*x*/, int /*y*/) override {}

    void SetOffset(int /*x*/, int /*y*/) override {}

    void SetMask(int /*set_mask*/, int /*check_mask*/) override {}

    void ClearImage(const psx::VideoRect& /*rect*/, std::uint8_t /*r*/, std::uint8_t /*g*/,
                    std::uint8_t /*b*/) override
    {
    }

    void LoadImage(const psx::VideoRect& /*rect*/, const std::uint32_t* /*pixels*/) override {}

    void StoreImage(const psx::VideoRect& /*rect*/, std::uint32_t* /*pixels*/) override {}

    void MoveImage(const psx::VideoRect& /*rect*/, unsigned int /*dst_x*/,
                   unsigned int /*dst_y*/) override
    {
    }

    int PushPrim(const std::uint32_t* /*packets*/, int max_len) override
    {
        ++m_prim_pushes;
        return max_len > 0 ? max_len : 0;
    }

    void FlushBuffer() override { ++m_flushes; }

    int ExequeSync() override { return 0; }

    [[nodiscard]] psx::FrameInfo GetFrameInfo() const override { return {}; }

    [[nodiscard]] bool CaptureSnapshot(std::vector<std::uint8_t>& vram_out,
                                       std::vector<std::uint8_t>& state_out) override
    {
        vram_out.clear();
        state_out.clear();
        return true;
    }

    [[nodiscard]] bool RestoreSnapshot(std::span<const std::uint8_t> /*vram_in*/,
                                       std::span<const std::uint8_t> /*state_in*/) override
    {
        return true;
    }

    [[nodiscard]] std::uint64_t PresentCount() const noexcept { return m_presents; }

    [[nodiscard]] std::uint64_t ResetCount() const noexcept { return m_resets; }

    [[nodiscard]] std::uint64_t PrimPushCount() const noexcept { return m_prim_pushes; }

    [[nodiscard]] std::uint64_t FlushCount() const noexcept { return m_flushes; }

    [[nodiscard]] bool DisplayEnabled() const noexcept { return m_display_enabled; }

private:
    std::uint64_t m_presents = 0U;
    std::uint64_t m_resets = 0U;
    std::uint64_t m_prim_pushes = 0U;
    std::uint64_t m_flushes = 0U;
    bool m_display_enabled = false;
};

} // namespace platform::gfx
