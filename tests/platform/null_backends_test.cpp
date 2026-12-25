#include "console/pad_bits.h"
#include "console/spu/audio.h"
#include "console/spu/resampler.h"

#include "base/math/endian.h"
#include "doctest.h"
#include "engine/assets/asset_source.h"
#include "platform/audio/null_audio.h"
#include "platform/input/null_input.h"
#include "platform/video/null_video.h"
#include "platform/video/video.h"

#include <array>
#include <cstdint>
#include <memory>

TEST_CASE("null backends")
{
    std::unique_ptr<runtime::IAssetSource> assets = std::make_unique<runtime::NullAssetSource>();
    CHECK(!assets->Exists("mods/example.txt"));
    CHECK(!assets->FileSize("mods/example.txt").has_value());
    CHECK(!assets->ReadAll("mods/example.txt").has_value());
    std::array<std::uint8_t, 8> buf{};
    CHECK(!assets->ReadAt("mods/example.txt", 0U, buf).has_value());
    CHECK(assets->Enumerate().empty());
    CHECK(!assets->FindEmiOverride("world00", 0U).has_value());

    platform::gfx::NullHostVideo video;
    platform::gfx::IHostVideo& video_iface = video;
    video_iface.Reset();
    video_iface.DisplayEnable(true);
    const std::array<std::uint32_t, 4> pkt{0U, 0U, 0U, 0U};
    CHECK(video_iface.PushPrim(pkt.data(), static_cast<int>(pkt.size())) == 4);
    video_iface.FlushBuffer();
    video_iface.Present(true);
    CHECK(video.ResetCount() == 1U);
    CHECK(video.DisplayEnabled());
    CHECK(video.PrimPushCount() == 1U);
    CHECK(video.FlushCount() == 1U);
    CHECK(video.PresentCount() == 1U);

    platform::audio::NullAudioOutput audio;
    platform::audio::IAudioOutput& audio_iface = audio;
    CHECK(audio_iface.Open());
    const std::array<std::int16_t, 8> pcm{1, 2, 3, 4, 5, 6, 7, 8};
    audio_iface.PushVBlank(pcm, 1U);
    audio_iface.SetVolume(0.5F);
    audio_iface.SetMuted(true);
    audio_iface.SetPaused(true);
    audio_iface.Flush();
    CHECK(audio.IsOpen());
    CHECK(audio.PushedFrames() == 4U);
    CHECK(audio.FlushCount() == 1U);
    CHECK(audio.IsMuted());
    CHECK(audio.IsPaused());
    CHECK(audio_iface.Stats().device_sample_rate == psx::kAudioSampleRate);
    audio_iface.Close();
    CHECK(!audio.IsOpen());

    platform::input::NullPadInputSource pad;
    platform::input::IPadInputSource& pad_iface = pad;
    CHECK(pad_iface.ConnectedCount() == 0);
    psx::PadDeviceState state{};
    CHECK(pad_iface.Sample(state) == 0);
    CHECK(!pad_iface.Rumble(1000U, 1000U, 100U));
    pad_iface.StopRumble();
}

TEST_CASE("endian fast path")
{
    constexpr std::array<std::uint8_t, 4> kBytes{0x12U, 0x34U, 0x56U, 0x78U};
    constexpr auto kLeConst = core::ReadInt<std::uint32_t, false>(kBytes.data());
    constexpr auto kBeConst = core::ReadInt<std::uint32_t, true>(kBytes.data());
    static_assert(kLeConst == 0x78563412U);
    static_assert(kBeConst == 0x12345678U);

    std::array<std::uint8_t, 4> out{};
    core::WriteInt<std::uint32_t, true>(out.data(), 0x12345678U);
    CHECK(out == kBytes);
    core::WriteInt<std::uint32_t, false>(out.data(), 0x78563412U);
    CHECK(out == kBytes);
}

TEST_CASE("audio resampler null guards")
{
    psx::AudioRingResampler resampler;
    resampler.Configure(psx::kAudioSampleRate, 256U);
    CHECK(resampler.Push(nullptr, 128U) == 0U);
    CHECK(resampler.PushDecimated(nullptr, 128U, 2U) == 0U);
}
