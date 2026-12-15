#include "engine/media/textures.h"

#include "base/fs.h"
#include "base/hash.h"
#include "base/log.h"
#include "engine/media/image_decode.h"
#include "engine/media/texture_decode_cache.h"
#include "engine/pack_archive.h"
#include "engine/perf_loading.h"
#include "engine/settings/options.h"
#include "platform/video/video.h"
#include "platform/window/host.h"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <format>
#include <memory>
#include <span>
#include <string_view>
#include <system_error>
#include <vector>

namespace engine
{
namespace
{

class TexturePack final : public frontend::ITextureSource
{
public:
    TexturePack(const Options& options, bool use_decode_cache)
        : m_files(options.pack_files), m_dump(options.texture_dump)
    {
        if (use_decode_cache)
        {
            const frontend::HostHardwareInfo hw = frontend::ProbeHostHardware();
            m_decode_cache = std::make_shared<media::TextureDecodeCache>(
                media::TextureDecodeCacheConfig::ForSystemRamMiB(hw.system_ram_mib));
        }
    }

    bool Resolve(int width, int height, std::span<const std::uint32_t> original,
                 std::span<std::uint32_t> output) override
    {
        const std::span<const std::uint8_t> data(
            reinterpret_cast<const std::uint8_t*>(original.data()), original.size_bytes());
        const auto id = std::format("{}x{}-{:016x}", width, height, core::Fnv1a64(data));
        Capture(id, data);
        if (!m_files)
        {
            return false;
        }
        const auto path = std::format("media/render/{}.rgba", id);
        if (m_files->FileSize(path))
        {
            if (!ResolveRawRgba(path, id, output))
            {
                return false;
            }
        }
        else if (!ResolvePng(width, height, id, output))
        {
            return false;
        }
        RestoreCoverage(static_cast<std::size_t>(width), original, output);
        if (!m_reported)
        {
            core::Log::Info("disc", "Using replacement texture {}", path);
            m_reported = true;
        }
        return true;
    }

private:
    static constexpr int kScale = 4;
    static constexpr std::size_t kMaxEncodedPngBytes = 16UZ * 1024UZ * 1024UZ;

    [[nodiscard]] bool ResolveRawRgba(std::string_view path, std::string_view id,
                                      std::span<std::uint32_t> output) const
    {
        const auto bytes = m_files->ReadAll(path, output.size_bytes());
        if (!bytes || bytes->size() != output.size_bytes())
        {
            core::Log::Error("disc", "Invalid texture {}, using native scaler", id);
            return false;
        }
        std::memcpy(output.data(), bytes->data(), bytes->size());
        return true;
    }

    [[nodiscard]] bool ResolvePng(int width, int height, std::string_view id,
                                  std::span<std::uint32_t> output) const
    {
        const auto png_path = std::format("media/render/{}.png", id);
        if (m_decode_cache)
        {
            if (const auto cached = m_decode_cache->TryGet(png_path))
            {
                return CopyDecoded(width, height, id, *cached, output);
            }
        }
        const auto encoded = m_files->ReadAll(png_path, kMaxEncodedPngBytes);
        if (!encoded)
        {
            return false;
        }
        const std::span<const std::uint8_t> raw(
            reinterpret_cast<const std::uint8_t*>(encoded->data()), encoded->size());
        if (m_decode_cache)
        {
            const auto decoded = m_decode_cache->DecodeOrGet(png_path, raw);
            return decoded != nullptr && CopyDecoded(width, height, id, *decoded, output);
        }
        const auto decoded = media::DecodeRgba(raw);
        return decoded && CopyDecoded(width, height, id, *decoded, output);
    }

    static bool CopyDecoded(int width, int height, std::string_view id,
                            const media::DecodedImage& decoded, std::span<std::uint32_t> output)
    {
        if (decoded.width != width * kScale || decoded.height != height * kScale ||
            decoded.rgba.size() != output.size_bytes())
        {
            core::Log::Error("disc", "Invalid PNG texture {}, using native scaler", id);
            return false;
        }
        std::memcpy(output.data(), decoded.rgba.data(), decoded.rgba.size());
        return true;
    }

    static void RestoreCoverage(std::size_t pitch, std::span<const std::uint32_t> original,
                                std::span<std::uint32_t> output)
    {
        constexpr std::uint32_t kRgb = 0x00FFFFFFU;
        for (std::size_t i = 0; i < original.size(); ++i)
        {
            const auto offset = (((i / pitch) * kScale * pitch) + (i % pitch)) * kScale;
            const auto pixel = original[i];
            for (std::size_t row = 0; row < kScale; ++row)
            {
                auto tile = output.subspan(offset + (row * pitch * kScale), kScale);
                for (auto& sample : tile)
                {
                    sample = pixel == 0 ? 0 : (sample & kRgb) | (pixel & ~kRgb);
                }
            }
        }
    }

    void Capture(std::string_view id, std::span<const std::uint8_t> data)
    {
        if (m_dump.empty() || data.size() > m_remaining)
        {
            return;
        }
        const auto file = m_dump / std::format("{}.bin", id);
        std::error_code ec;
        if (!std::filesystem::exists(file, ec) && !ec && core::WriteFileAtomic(file, data))
        {
            m_remaining -= data.size();
        }
    }

    std::shared_ptr<const PackSet> m_files;
    std::shared_ptr<media::TextureDecodeCache> m_decode_cache;
    std::filesystem::path m_dump;
    static constexpr std::size_t kCaptureBudget = 256UZ * 1024 * 1024;
    std::size_t m_remaining = kCaptureBudget;
    bool m_reported = false;
};
}

bool InstallTextures(const Options& options, const Settings* settings, DiskWorker* worker)
{
    if (options.vanilla)
    {
        return true;
    }
    std::error_code ec;
    if (!options.texture_dump.empty() &&
        !std::filesystem::create_directories(options.texture_dump, ec))
    {
        core::Log::Error("disc", "Choose a fresh capture directory");
        return false;
    }
    if (options.pack_files || !options.texture_dump.empty())
    {
        (void)worker;
        const bool use_cache = settings != nullptr &&
                               PerfRuntimePolicy::Resolve(options, *settings).async_texture_decode;
        frontend::SetTextureSource(std::make_unique<TexturePack>(options, use_cache));
    }
    return true;
}
}
