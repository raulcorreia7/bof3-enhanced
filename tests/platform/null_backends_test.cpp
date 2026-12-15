#include "console/pad_bits.h"
#include "console/spu/audio.h"
#include "console/spu/resampler.h"

#include "base/endian.h"
#include "engine/asset_source.h"
#include "platform/audio/null_audio.h"
#include "platform/input/null_input.h"
#include "platform/video/null_video.h"
#include "platform/video/video.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <source_location>
#include <vector>

namespace
{

void Check(bool ok, std::source_location where = std::source_location::current())
{
    if (!ok)
    {
        std::fprintf(stderr, "%s:%u failed\n", where.file_name(), where.line());
        std::exit(1);
    }
}

void TestNullBackends()
{
    std::unique_ptr<engine::IAssetSource> assets = std::make_unique<engine::NullAssetSource>();
    Check(!assets->Exists("mods/example.txt"));
    Check(!assets->FileSize("mods/example.txt").has_value());
    Check(!assets->ReadAll("mods/example.txt").has_value());
    std::array<std::uint8_t, 8> buf{};
    Check(!assets->ReadAt("mods/example.txt", 0U, buf).has_value());
    Check(assets->Enumerate().empty());
    Check(!assets->FindEmiOverride("world00", 0U).has_value());

    frontend::NullHostVideo video;
    frontend::IHostVideo& video_iface = video;
    video_iface.Reset();
    video_iface.DisplayEnable(true);
    const std::array<std::uint32_t, 4> pkt{0U, 0U, 0U, 0U};
    Check(video_iface.PushPrim(pkt.data(), static_cast<int>(pkt.size())) == 4);
    video_iface.FlushBuffer();
    video_iface.Present(true);
    Check(video.ResetCount() == 1U && video.DisplayEnabled() && video.PrimPushCount() == 1U &&
          video.FlushCount() == 1U && video.PresentCount() == 1U);

    frontend::NullAudioOutput audio;
    frontend::IAudioOutput& audio_iface = audio;
    Check(audio_iface.Open());
    const std::array<std::int16_t, 8> pcm{1, 2, 3, 4, 5, 6, 7, 8};
    audio_iface.PushVBlank(pcm, 1U);
    audio_iface.SetVolume(0.5F);
    audio_iface.SetMuted(true);
    audio_iface.SetPaused(true);
    audio_iface.Flush();
    Check(audio.IsOpen() && audio.PushedFrames() == 4U && audio.FlushCount() == 1U &&
          audio.IsMuted() && audio.IsPaused());
    Check(audio_iface.Stats().device_sample_rate == psx::kAudioSampleRate);
    audio_iface.Close();
    Check(!audio.IsOpen());

    frontend::NullPadInputSource pad;
    frontend::IPadInputSource& pad_iface = pad;
    Check(pad_iface.ConnectedCount() == 0);
    psx::PadDeviceState state{};
    Check(pad_iface.Sample(state) == 0);
    Check(!pad_iface.Rumble(1000U, 1000U, 100U));
    pad_iface.StopRumble();
}

void TestEndianFastPath()
{
    constexpr std::array<std::uint8_t, 4> kBytes{0x12U, 0x34U, 0x56U, 0x78U};
    constexpr auto kLeConst = core::ReadInt<std::uint32_t, false>(kBytes.data());
    constexpr auto kBeConst = core::ReadInt<std::uint32_t, true>(kBytes.data());
    static_assert(kLeConst == 0x78563412U);
    static_assert(kBeConst == 0x12345678U);

    const auto le_rt = core::ReadInt<std::uint32_t, false>(kBytes.data());
    const auto be_rt = core::ReadInt<std::uint32_t, true>(kBytes.data());
    Check(le_rt == kLeConst && be_rt == kBeConst);

    std::array<std::uint8_t, 4> out{};
    core::WriteInt<std::uint32_t, true>(out.data(), 0x12345678U);
    Check(out == kBytes);
    core::WriteInt<std::uint32_t, false>(out.data(), 0x78563412U);
    Check(out == kBytes);
}

void TestAudioResamplerHardening()
{
    psx::AudioRingResampler resampler;
    resampler.Configure(psx::kAudioSampleRate, 256U);
    // Null / zero guards
    Check(resampler.Push(nullptr, 128U) == 0U);
    Check(resampler.PushDecimated(nullptr, 128U, 2U) == 0U);

    // Push stereo signal and pull back cleanly
    std::vector<std::int16_t> in(2048UZ * 2UZ, 12000);
    Check(resampler.Push(in.data(), 2048U) == 2048U);
    std::vector<float> out(512UZ * 2UZ, 0.0F);
    resampler.PullFloat(out.data(), 512U, false, 1.0F);
    bool nonzero = false;
    for (const float s : out)
    {
        if (s != 0.0F)
        {
            nonzero = true;
            break;
        }
    }
    Check(nonzero);

    // Flush resets cleanly
    resampler.Flush();
    resampler.PullFloat(out.data(), 256U, false, 1.0F);
    Check(resampler.FillFrames() == 0U);
}

} // namespace

int main()
{
    TestNullBackends();
    TestEndianFastPath();
    TestAudioResamplerHardening();
    return 0;
}
