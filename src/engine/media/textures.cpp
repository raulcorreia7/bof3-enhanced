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
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace engine
{
namespace
{

class TexturePack final : public frontend::ITextureSource
{
public:
    TexturePack(const Options& options, bool use_decode_cache,
                std::span<const std::filesystem::path> mod_packs)
        : m_base_paths(options.packs), m_dump(options.texture_dump)
    {
        if (use_decode_cache)
        {
            const frontend::HostHardwareInfo hw = frontend::ProbeHostHardware();
            m_decode_cache = std::make_shared<media::TextureDecodeCache>(
                media::TextureDecodeCacheConfig::ForSystemRamMiB(hw.system_ram_mib));
        }
        m_mod_paths.assign(mod_packs.begin(), mod_packs.end());
        m_files = BuildFiles();
    }

    [[nodiscard]] bool SetModPacks(std::span<const std::filesystem::path> packs) override
    {
        std::vector<std::filesystem::path> next(packs.begin(), packs.end());
        if (next == m_mod_paths)
        {
            return false;
        }
        m_mod_paths = std::move(next);
        m_files = BuildFiles();
        return true;
    }

    bool Resolve(int width, int height, const frontend::TextureSourceInfo& info,
                 std::span<const std::uint32_t> original, std::span<std::uint32_t> output) override
    {
        const std::span<const std::uint8_t> data(
            reinterpret_cast<const std::uint8_t*>(original.data()), original.size_bytes());
        const auto id = std::format("{}x{}-{:016x}", width, height, core::Fnv1a64(data));
        Capture(id, data, width, height, info);
        if (!m_files)
        {
            return false;
        }
        const auto raw_path = std::format("media/render/{}.rgba", id);
        const auto png_path = std::format("media/render/{}.png", id);
        const bool raw = m_files->FileSize(raw_path).has_value();
        if (raw)
        {
            if (!ResolveRawRgba(raw_path, id, output))
            {
                return false;
            }
        }
        else if (!m_files->FileSize(png_path) || !ResolvePng(width, height, id, output))
        {
            return false;
        }
        RestoreCoverage(static_cast<std::size_t>(width), original, output);
        if (!m_reported)
        {
            core::Log::Info("disc", "Using replacement texture {}", raw ? raw_path : png_path);
            m_reported = true;
        }
        return true;
    }

private:
    static constexpr int kScale = 4;
    static constexpr std::size_t kMaxEncodedPngBytes = 16UZ * 1024UZ * 1024UZ;

    [[nodiscard]] std::shared_ptr<PackSet> BuildFiles() const
    {
        auto files = std::make_shared<PackSet>();
        for (const auto& path : m_base_paths)
        {
            if (auto pack = PackArchive::Open(path))
            {
                files->Add(std::move(pack));
            }
        }
        constexpr PackLimits kModLimits{.max_entries = 1024UZ,
                                        .max_total_size = 64UZ * 1024UZ * 1024UZ};
        for (const auto& path : m_mod_paths)
        {
            if (auto pack = PackArchive::Open(path, kModLimits))
            {
                files->Add(std::move(pack));
            }
        }
        return files;
    }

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

    void Capture(std::string_view id, std::span<const std::uint8_t> data, int width, int height,
                 const frontend::TextureSourceInfo& info)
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
            const std::string sidecar =
                std::format(
                    R"({{"id":"{}","width":{},"height":{},"page_x":{},"page_y":{},"bpp":{},"clut":{}}})",
                    id, width, height, info.page_x, info.page_y, info.bpp, info.clut) +
                "\n";
            const auto meta = m_dump / std::format("{}.json", id);
            (void)core::WriteFileAtomic(
                meta, std::span<const std::uint8_t>(
                          reinterpret_cast<const std::uint8_t*>(sidecar.data()), sidecar.size()));
        }
    }

    std::vector<std::filesystem::path> m_base_paths;
    std::vector<std::filesystem::path> m_mod_paths;
    std::shared_ptr<PackSet> m_files;
    std::shared_ptr<media::TextureDecodeCache> m_decode_cache;
    std::filesystem::path m_dump;
    static constexpr std::size_t kCaptureBudget = 256UZ * 1024 * 1024;
    std::size_t m_remaining = kCaptureBudget;
    bool m_reported = false;
};
}

bool InstallTextures(const Options& options, const Settings* settings, DiskWorker* worker,
                     std::span<const std::filesystem::path> mod_packs)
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
    (void)worker;
    const bool use_cache =
        settings != nullptr && PerfRuntimePolicy::Resolve(options, *settings).async_texture_decode;
    frontend::SetTextureSource(std::make_unique<TexturePack>(options, use_cache, mod_packs));
    return true;
}
}
