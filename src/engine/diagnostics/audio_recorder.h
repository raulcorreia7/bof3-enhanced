#pragma once

#include "engine/core/memory/raii.h"

#include <cstdint>
#include <filesystem>
#include <span>

namespace runtime
{

class AudioRecorder
{
public:
    AudioRecorder() = default;
    ~AudioRecorder();

    AudioRecorder(const AudioRecorder&) = delete;
    AudioRecorder& operator=(const AudioRecorder&) = delete;

    bool Open(const std::filesystem::path& wav);

    [[nodiscard]] bool IsOpen() const noexcept { return static_cast<bool>(m_file); }

    [[nodiscard]] std::uint64_t FramesWritten() const noexcept { return m_frames_written; }

    [[nodiscard]] std::uint64_t LastWriteFrames() const noexcept { return m_last_write_frames; }

    void Write(std::span<const std::int16_t> stereo_samples);
    void Close();

private:
    [[nodiscard]] std::uint32_t DataBytes() const noexcept;
    void WriteHeader(std::uint32_t data_bytes);

    core::memory::UniqueFile m_file;
    std::uint64_t m_frames_written = 0;
    std::uint64_t m_last_write_frames = 0;
};

} // namespace runtime
