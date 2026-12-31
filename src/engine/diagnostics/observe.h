#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string_view>

namespace runtime
{
struct FrameSample;
struct Options;
struct ProgramImage;
class AudioRecorder;
class CrashReporter;
class DigestLogger;
class OverlayRegistry;

inline constexpr int kObserveReached = 0;
inline constexpr int kObserveTimeout = 2;

class SessionObserver
{
public:
    SessionObserver() noexcept;
    ~SessionObserver();

    SessionObserver(const SessionObserver&) = delete;
    SessionObserver& operator=(const SessionObserver&) = delete;
    SessionObserver(SessionObserver&&) = delete;
    SessionObserver& operator=(SessionObserver&&) = delete;

    void Start(const Options& options, std::span<const ProgramImage> images,
               AudioRecorder* audio_out = nullptr, DigestLogger* digest_log = nullptr);

    void SetDigestLogger(DigestLogger* digest_log) noexcept;
    void SetCrashReporter(std::function<CrashReporter*()> provider);

    void OnVBlank(std::int64_t vblank, bool display_on);
    void RecordSceneTransition(std::int64_t vblank, std::int32_t scenario_id, std::uint16_t area_id,
                               bool in_battle, std::uint8_t phase);
    void OnTick(const FrameSample& sample, bool presented);
    [[nodiscard]] std::optional<std::int64_t> EventVBlank(std::string_view event) const;
    void OnImagesChanged(const OverlayRegistry& registry);
    [[noreturn]] void Finish(int status, const char* reason);
    void WriteReport(int status, const char* reason);

private:
    struct Impl;
    Impl& EnsureImpl();
    std::unique_ptr<Impl> m_impl;
};

} // namespace runtime
