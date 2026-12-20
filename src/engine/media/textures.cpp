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

constexpr std::uint32_t kStp = 0x80000000U;
constexpr std::uint32_t kEmissionMask = 0x7F000000U;

// Only authored masks repurpose the low seven bits of the original STP byte.
constexpr std::uint32_t BrightmapAlpha(std::uint32_t pixel, std::uint8_t red) noexcept
{
    constexpr unsigned kAlphaShift = 24U;
    return (pixel & kStp) | (static_cast<std::uint32_t>(red >> 1U) << kAlphaShift);
}

static_assert(BrightmapAlpha(UINT32_MAX, 0) == kStp);
static_assert(BrightmapAlpha(~kStp, UINT8_MAX) == kEmissionMask);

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
        // Pack priority can change the bytes behind an unchanged render key.
        if (m_decode_cache)
        {
            m_decode_cache->Clear();
        }
        m_reported = false;
        return true;
    }

    bool Resolve(int width, int height, const frontend::TextureSourceInfo& info,
                 std::span<const std::uint32_t> original, std::span<std::uint32_t> output) override
    {
        if (info.authored_brightmap)
        {
            *info.authored_brightmap = false;
        }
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
        else if (!m_files->FileSize(png_path) || !ResolvePng(width, height, png_path, output))
        {
            return false;
        }
        media::TextureDecodeCache::ImagePtr mask;
        if (info.authored_brightmap)
        {
            mask = Brightmap(width, height, id);
            *info.authored_brightmap = mask != nullptr;
        }
        RestoreCoverage(static_cast<std::size_t>(width), original, output, mask.get());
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
        constexpr PackLimits kModLimits{
            .max_entries = 1024UZ,
            .max_total_size = 64UZ * 1024UZ * 1024UZ,
        };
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

    [[nodiscard]] media::TextureDecodeCache::ImagePtr
    ReadImage(std::string_view path, const media::ImageDecodeLimits& limits = {}) const
    {
        if (m_decode_cache)
        {
            if (const auto cached = m_decode_cache->TryGet(path))
            {
                return cached;
            }
        }
        const auto encoded = m_files->ReadAll(path, kMaxEncodedPngBytes);
        if (!encoded)
        {
            return {};
        }
        const std::span<const std::uint8_t> raw(
            reinterpret_cast<const std::uint8_t*>(encoded->data()), encoded->size());
        constexpr std::string_view kPngSignature = "\x89PNG\r\n\x1a\n";
        if (path.starts_with("media/brightmaps/") &&
            (raw.size() < kPngSignature.size() ||
             std::memcmp(raw.data(), kPngSignature.data(), kPngSignature.size()) != 0))
        {
            return {};
        }
        if (m_decode_cache)
        {
            return m_decode_cache->DecodeOrGet(path, raw, limits);
        }
        auto decoded = media::DecodeRgba(raw, limits);
        return decoded ? std::make_shared<media::DecodedImage>(std::move(*decoded)) : nullptr;
    }

    [[nodiscard]] media::TextureDecodeCache::ImagePtr Brightmap(int width, int height,
                                                                std::string_view id) const
    {
        const auto path = std::format("media/brightmaps/{}.png", id);
        if (!m_files->FileSize(path))
        {
            return {};
        }
        auto image = ReadImage(path, {.max_width = width, .max_height = height});
        if (!image || image->width != width || image->height != height)
        {
            core::Log::Warn("disc", "Invalid brightmap {}, expected {}x{}, using palette", path,
                            width, height);
            return {};
        }
        return image;
    }

    [[nodiscard]] bool ResolvePng(int width, int height, std::string_view path,
                                  std::span<std::uint32_t> output) const
    {
        const auto image = ReadImage(path);
        if (!image)
        {
            return false;
        }
        const auto& decoded = *image;
        if (decoded.width != width * kScale || decoded.height != height * kScale ||
            decoded.rgba.size() != output.size_bytes())
        {
            core::Log::Error("disc", "Invalid PNG texture {}, using native scaler", path);
            return false;
        }
        std::memcpy(output.data(), decoded.rgba.data(), decoded.rgba.size());
        return true;
    }

    static void RestoreCoverage(std::size_t pitch, std::span<const std::uint32_t> original,
                                std::span<std::uint32_t> output, const media::DecodedImage* mask)
    {
        constexpr std::uint32_t kRgb = 0x00FFFFFFU;
        for (std::size_t i = 0; i < original.size(); ++i)
        {
            const auto offset = (((i / pitch) * kScale * pitch) + (i % pitch)) * kScale;
            const auto pixel = original[i];
            constexpr std::size_t kRgbaChannels = 4;
            const auto alpha =
                mask ? BrightmapAlpha(pixel, mask->rgba[i * kRgbaChannels]) : pixel & ~kRgb;
            for (std::size_t row = 0; row < kScale; ++row)
            {
                auto tile = output.subspan(offset + (row * pitch * kScale), kScale);
                for (auto& sample : tile)
                {
                    sample = pixel == 0 ? 0 : (sample & kRgb) | alpha;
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
