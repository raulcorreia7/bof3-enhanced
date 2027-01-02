#include "engine/media/textures.h"

#include "compat/psx/gpu/video.h"
#include "engine/assets/pack_archive.h"
#include "engine/assets/perf_loading.h"
#include "engine/core/fs/fs.h"
#include "engine/core/jobs/task_pool.h"
#include "engine/core/log/log.h"
#include "engine/core/math/endian.h"
#include "engine/core/math/hash.h"
#include "engine/media/brightmap_rules.h"
#include "engine/media/image_decode.h"
#include "engine/media/presentation_assets.h"
#include "engine/media/sprite_extensions.h"
#include "engine/media/texture_decode_cache.h"
#include "engine/platform/video/render_overrides.h"
#include "engine/platform/video/texture_source.h"
#include "engine/platform/window/host.h"
#include "engine/settings/options.h"

#include <algorithm>
#include <ankerl/unordered_dense.h>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <memory>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace runtime
{
namespace
{

constexpr std::uint32_t kRgb = 0x00FFFFFFU;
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

constexpr std::uint8_t kVisible = 128;

constexpr std::uint32_t CoveredSample(std::uint32_t sample, std::uint32_t alpha,
                                      std::uint8_t coverage) noexcept
{
    return coverage >= kVisible ? (sample & kRgb) | alpha : 0U;
}

static_assert(CoveredSample(UINT32_MAX, kStp, kVisible - 1U) == 0U);
static_assert(CoveredSample(UINT32_MAX, 0U, kVisible) == kRgb);
static_assert(CoveredSample(UINT32_MAX, BrightmapAlpha(kStp, UINT8_MAX), kVisible) == UINT32_MAX);

using OffsetTable = ankerl::unordered_dense::map<std::uint64_t, psx::SpriteOffset>;

OffsetTable ReadOffsets(const PackArchive& pack)
{
    constexpr std::size_t kKeyBytes = sizeof(std::uint64_t);
    constexpr std::size_t kRow = kKeyBytes + 2;
    constexpr int kMaxOffset = 32;
    const auto bytes = pack.ReadAll("media/motion/offsets.v1");
    if (!bytes || bytes->size() % kRow != 0)
    {
        return {};
    }
    OffsetTable offsets;
    offsets.reserve(bytes->size() / kRow);
    const auto* data = reinterpret_cast<const std::uint8_t*>(bytes->data());
    for (std::size_t pos = 0; pos < bytes->size(); pos += kRow)
    {
        const auto key = core::endian::ReadLe64(data + pos);
        const psx::SpriteOffset point{
            std::bit_cast<std::int8_t>(data[pos + kKeyBytes]),
            std::bit_cast<std::int8_t>(data[pos + kKeyBytes + 1]),
        };
        if (key == 0 || std::abs(point.x) > kMaxOffset || std::abs(point.y) > kMaxOffset ||
            !offsets.emplace(key, point).second)
        {
            return {};
        }
    }
    return offsets;
}

class TexturePack final : public platform::gfx::ITextureSource
{
public:
    TexturePack(const Options& options, bool use_decode_cache,
                std::span<const std::filesystem::path> mod_packs)
        : m_dump(options.texture_dump), m_vanilla(options.vanilla),
          m_async_decode(use_decode_cache && !PerfRuntimePolicy::IsDeterministicMode(options) &&
                         !options.headless && !options.offscreen)
    {
        if (m_vanilla)
        {
            return;
        }
        if (use_decode_cache)
        {
            const platform::HostHardwareInfo hw = platform::ProbeHostHardware();
            m_decode_cache = std::make_shared<platform::media::TextureDecodeCache>(
                platform::media::TextureDecodeCacheConfig::ForSystemRamMiB(hw.system_ram_mib));
        }
        std::vector<PresentationLayer> base;
        if (options.pack_files)
        {
            std::ranges::copy_if(options.pack_files->Archives(), std::back_inserter(base),
                                 [](const auto& pack) { return IsVisual(*pack); });
        }
        else if (!OpenLayers(options.packs, base))
        {
            return;
        }
        m_base_paths = options.packs;
        if (base.empty())
        {
            if (!SetModPacks(mod_packs))
            {
                platform::gfx::SetPackRenderOverrides({});
            }
            return;
        }
        if (Publish(base, mod_packs) || (!mod_packs.empty() && Publish(base, {})))
        {
            m_base_count = base.size();
        }
    }

    [[nodiscard]] std::shared_ptr<const SpellRecipe>
    Spell(std::uint16_t ability, std::uint16_t module) const noexcept override
    {
        return m_assets.Spell(ability, module);
    }

    [[nodiscard]] bool Reload() override
    {
        if (m_vanilla)
        {
            return false;
        }
        if (m_base_paths.empty())
        {
            return Publish(m_assets.Layers().first(m_base_count), m_mod_paths);
        }
        std::vector<PresentationLayer> base;
        if (!OpenLayers(m_base_paths, base) || !Publish(base, m_mod_paths))
        {
            return false;
        }
        m_base_count = base.size();
        return true;
    }

    [[nodiscard]] psx::SpriteOffset SpriteOffsetFor(const void* packet) const noexcept override
    {
        if (!m_offsets.empty())
        {
            bool mirror = false;
            const auto key = psx::SpriteStepKey(packet, mirror);
            if (const auto it = m_offsets.find(key); it != m_offsets.end())
            {
                auto offset = it->second;
                if (mirror)
                {
                    offset.x = static_cast<std::int8_t>(-offset.x);
                }
                return offset;
            }
        }
        return {};
    }

    [[nodiscard]] bool HasItemIcons() const noexcept override { return m_assets.HasIcons(); }

    [[nodiscard]] std::uint64_t SpriteExtensionRevision() const noexcept override
    {
        return m_sprite_ext.Revision();
    }

    [[nodiscard]] std::size_t
    MatchSpriteExtensions(std::uint16_t area, std::span<const std::uint8_t> active_cells,
                          std::size_t origin_index, std::span<psx::SpriteExtensionTile> out,
                          std::uint8_t* covered_sides) const noexcept override
    {
        return m_sprite_ext.Match(area, active_cells, origin_index, out, covered_sides);
    }

    [[nodiscard]] psx::SpriteComposition
    ComposeSprite(const psx::SpriteState& state,
                  const psx::SpriteCell& cell) const noexcept override
    {
        return m_sprite_ext.Compose(state, cell);
    }

    [[nodiscard]] std::optional<platform::gfx::SpriteExtensionImage>
    DecodeSpriteExtension(std::uint32_t id, bool prefer_4x) const override
    {
        auto decoded = m_sprite_ext.Decode(id, prefer_4x);
        if (!decoded)
        {
            return std::nullopt;
        }
        return platform::gfx::SpriteExtensionImage{
            .width = decoded->width,
            .height = decoded->height,
            .scale = decoded->scale,
            .rgba = std::move(decoded->rgba),
        };
    }

    [[nodiscard]] bool SetModPacks(std::span<const std::filesystem::path> packs) override
    {
        if (m_vanilla || std::ranges::equal(packs, m_mod_paths))
        {
            return false;
        }
        return Publish(m_assets.Layers().first(m_base_count), packs);
    }

private:
    static bool IsVisual(const PackArchive& pack)
    {
        static constexpr std::array folders{"assets/materials",
                                            "assets/textures",
                                            "assets/sprites",
                                            "assets/lighting",
                                            "assets/spells",
                                            "media/render",
                                            "media/items",
                                            "media/normals",
                                            "media/orm",
                                            "media/emissive",
                                            "media/brightmaps",
                                            "media/sprite_extensions",
                                            "media/motion/offsets.v1",
                                            "media/materials/render.toml"};
        return std::ranges::any_of(folders, [&](const auto name)
                                   { return pack.Find(name) != PackEntry::Missing; });
    }

    static bool OpenLayers(std::span<const std::filesystem::path> paths,
                           std::vector<PresentationLayer>& layers)
    {
        for (const auto& path : paths)
        {
            auto pack = core::fs::IsDirectory(path) ? PackArchive::OpenDirectory(path)
                                                    : PackArchive::Open(path);
            if (!pack)
            {
                core::Log::Warn("disc", "Failed to open presentation layer {}",
                                path.filename().string());
                return false;
            }
            if (IsVisual(*pack))
            {
                layers.emplace_back(std::move(pack));
            }
        }
        return true;
    }

    bool Publish(std::span<const PresentationLayer> base,
                 std::span<const std::filesystem::path> packs)
    {
        std::vector<PresentationLayer> layers(base.begin(), base.end());
        PresentationAssets staged;
        if (!OpenLayers(packs, layers) || !staged.Build(std::move(layers)))
        {
            return false;
        }
        std::vector<std::filesystem::path> paths(packs.begin(), packs.end());
        m_offsets.clear();
        for (const auto& archive : base)
        {
            if (archive->Find("media/motion/offsets.v1") == PackEntry::File)
            {
                m_offsets = ReadOffsets(*archive);
            }
        }
        m_sprite_ext.Clear();
        for (const auto& archive : staged.Layers())
        {
            if (archive->Find("media/sprite_extensions") == PackEntry::Directory)
            {
                m_sprite_ext.MountArchive(archive);
            }
        }
        m_assets = std::move(staged);
        m_features = {.painted = m_assets.NeedsRgbaHash(),
                      .indexed = m_assets.UsesPalette(),
                      .scoped = m_assets.HasScopedMaterials(),
                      .spells = m_assets.HasSpells()};
        m_mod_paths = std::move(paths);
        m_pending.reset();
        if (m_async_decode)
        {
            m_paused_replay = std::make_shared<std::atomic_bool>(false);
        }
        if (m_decode_cache)
        {
            m_decode_cache->Clear();
        }
        m_reported_item = false;
        platform::gfx::SetPackRenderOverrides(m_assets.Lighting());
        return true;
    }

    static void ClearResolveOutputs(const platform::gfx::TextureSourceInfo& info) noexcept
    {
        if (info.authored_brightmap != nullptr)
        {
            *info.authored_brightmap = false;
        }
        if (info.has_normal != nullptr)
        {
            *info.has_normal = false;
        }
        if (info.has_orm != nullptr)
        {
            *info.has_orm = false;
        }
        if (info.companion_only != nullptr)
        {
            *info.companion_only = false;
        }
    }

    using Image = platform::media::TextureDecodeCache::ImagePtr;
    using Source = platform::gfx::TextureSourceInfo;

    struct Replacement
    {
        const MaterialImage* albedo = nullptr;
        Image normal;
        Image orm;
        Image height;
        Image emission;
        Image palette;
    };

    static const MaterialImage* File(const MaterialView& channels, std::size_t slot)
    {
        const auto* asset = channels[slot];
        return asset && asset->state == MaterialAbi::kSet ? asset : nullptr;
    }

    [[nodiscard]] static Image ReadRaw(const MaterialImage& file,
                                       std::initializer_list<std::pair<int, int>> dimensions)
    {
        const auto size = file.archive->FileSize(file.path);
        for (const auto& [width, height] : dimensions)
        {
            const auto count = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
            if (size != count * kRgba)
            {
                continue;
            }
            auto image = std::make_shared<platform::media::DecodedImage>();
            image->width = width;
            image->height = height;
            image->rgba.resize(count * kRgba);
            const auto bytes = std::as_writable_bytes(std::span(image->rgba));
            return file.archive->Read(file.path, 0, bytes) == bytes.size() ? image : nullptr;
        }
        return {};
    }

    [[nodiscard]] Image ReadMap(const MaterialImage* file, int width, int height) const
    {
        if (!file)
        {
            return {};
        }
        const auto& path = file->path;
        if (path.ends_with(".rgba"))
        {
            return ReadRaw(*file, {{width, height}, {width * kScale, height * kScale}});
        }
        auto img = ReadImage(*file->archive, path,
                             {.max_width = width * kScale, .max_height = height * kScale});
        if (img && !((img->width == width && img->height == height) ||
                     (img->width == width * kScale && img->height == height * kScale)))
        {
            core::Log::Warn("disc", "Invalid material map {}, expected {}x{} or {}x{}", path, width,
                            height, width * kScale, height * kScale);
            return {};
        }
        return img;
    }

    [[nodiscard]] Image ReadPalette(const MaterialImage* file) const
    {
        if (!file)
        {
            return {};
        }
        constexpr int kSlots = 256;
        constexpr int kSmall = 16;
        if (file->path.ends_with(".rgba"))
        {
            return ReadRaw(*file, {{kSmall, 1}, {kSlots, 1}});
        }
        auto img =
            ReadImage(*file->archive, file->path, {.max_width = kSlots, .max_height = kSlots});
        if (!img || (img->width * img->height != kSmall && img->width * img->height != kSlots))
        {
            return {};
        }
        return img;
    }

    static bool ResolvePalette(const Source& info, const Replacement& maps, int width,
                               std::span<std::uint32_t> output)
    {
        if (!maps.palette && (!maps.albedo || maps.albedo->hint != MaterialAbi::kIndex8))
        {
            return true;
        }
        const auto& palette = maps.palette;
        const auto slots = palette ? palette->rgba.size() / kRgba : info.palette.size();
        if (slots == 0U ||
            (!maps.albedo && info.indices.size() != output.size() / (kScale * kScale)))
        {
            return false;
        }
        const auto pitch = static_cast<std::size_t>(width);
        for (std::size_t i = 0; i < output.size(); ++i)
        {
            const auto source = i / (pitch * kScale * kScale) * pitch + (i / kScale) % pitch;
            const auto slot = maps.albedo ? (output[i] & 255U) : info.indices[source];
            if (slot >= slots)
            {
                return false;
            }
            if (palette)
            {
                std::memcpy(&output[i], palette->rgba.data() + kRgba * slot, kRgba);
            }
            else
            {
                output[i] = info.palette[slot];
            }
        }
        return true;
    }

    static float SampleHeight(const platform::media::DecodedImage& img, int x, int y, int scale)
    {
        const auto sx = static_cast<std::size_t>(std::clamp(x / scale, 0, img.width - 1));
        const auto sy = static_cast<std::size_t>(std::clamp(y / scale, 0, img.height - 1));
        return img.rgba[(sy * static_cast<std::size_t>(img.width) + sx) * kRgba] / 255.0F;
    }

    static void DetailNormal(std::span<std::uint32_t> pixels, const MaterialView& channels,
                             const Replacement& maps, int out_w)
    {
        const auto* base = File(channels, MaterialAbi::kNormal);
        const auto* relief = File(channels, MaterialAbi::kHeight);
        if (!relief && (!base || (base->hint != MaterialAbi::kNormalXy && base->strength == 1.0F)))
        {
            return;
        }
        // Height is a field, not a second color. Fold its gradients into the tangent normal
        // once before mip generation, leaving alpha available for the authored height.
        const auto encode = [](float n)
        { return static_cast<std::uint32_t>(std::lround((n + 1.0F) * 127.5F)); };
        const auto pitch = static_cast<std::size_t>(out_w);
        for (std::size_t i = 0; i < pixels.size(); ++i)
        {
            const auto p = pixels[i];
            const float gain = base ? base->strength : 0.0F;
            float nx = (static_cast<float>(p & 255U) / 127.5F - 1.0F) * gain;
            float ny = (static_cast<float>((p >> 8U) & 255U) / 127.5F - 1.0F) * gain;
            const float nz = std::sqrt(std::max(0.0F, 1.0F - nx * nx - ny * ny));
            std::uint32_t h = p >> 24U;
            if (maps.height && relief)
            {
                const int scale = out_w / maps.height->width;
                const int x = static_cast<int>(i % pitch);
                const int y = static_cast<int>(i / pitch);
                const auto sample = [&](int dx, int dy)
                { return SampleHeight(*maps.height, x + dx * scale, y + dy * scale, scale); };
                nx += (sample(-1, 0) - sample(1, 0)) * relief->strength;
                ny += (sample(0, -1) - sample(0, 1)) * relief->strength;
                h = static_cast<std::uint32_t>(std::lround(sample(0, 0) * 255.0F));
            }
            const float length = std::sqrt(nx * nx + ny * ny + nz * nz);
            const float inv = length > 0.0F ? 1.0F / length : 0.0F;
            pixels[i] = encode(nx * inv) | encode(ny * inv) << 8U |
                        encode(length > 0.0F ? nz * inv : 1.0F) << 16U | (h << 24U);
        }
    }

    static void WriteMaps(const Source& info, const MaterialView& channels, const Replacement& maps,
                          int width, int height)
    {
        if (info.authored_brightmap)
        {
            *info.authored_brightmap = maps.emission != nullptr;
        }
        if ((maps.normal || maps.height) && info.normal_rgba)
        {
            if (maps.normal)
            {
                ExpandMapToScaled(*maps.normal, width, height, *info.normal_rgba);
            }
            else
            {
                info.normal_rgba->resize(static_cast<std::size_t>(width) *
                                             static_cast<std::size_t>(height) * kScale * kScale,
                                         0U);
            }
            DetailNormal(*info.normal_rgba, channels, maps, width * kScale);
            if (info.has_normal)
            {
                *info.has_normal = true;
            }
        }
        if (maps.orm && info.orm_rgba)
        {
            ExpandMapToScaled(*maps.orm, width, height, *info.orm_rgba);
            if (info.has_orm)
            {
                *info.has_orm = true;
            }
        }
    }

    [[nodiscard]] static platform::media::TextureDecodeCache::ImagePtr
    BuildSpectralFallbackMask(int width, int height, std::span<const std::uint32_t> original,
                              std::string_view id)
    {
        const auto active_rules = ActiveBrightmapRules();
        if (active_rules == nullptr || active_rules->rules.empty() || IsSpectralTextureExcluded(id))
        {
            return {};
        }
        const auto count = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
        if (original.size() < count)
        {
            return {};
        }
        constexpr std::size_t kRgbaChannels = 4U;
        constexpr float kByteMax = 255.0F;
        auto mask = std::make_shared<platform::media::DecodedImage>();
        mask->width = width;
        mask->height = height;
        mask->rgba.resize(count * kRgbaChannels, 0U);
        bool any_lit = false;
        for (std::size_t i = 0U; i < count; ++i)
        {
            const std::uint32_t px = original[i];
            const auto r = static_cast<std::uint8_t>(px & 0xFFU);
            const auto g = static_cast<std::uint8_t>((px >> 8U) & 0xFFU);
            const auto b = static_cast<std::uint8_t>((px >> 16U) & 0xFFU);
            const auto a = static_cast<std::uint8_t>((px >> 24U) != 0U ? 255U : 0U);
            const float gain = EvaluateSpectralBrightmap(*active_rules, r, g, b, a);
            if (gain <= 0.0F)
            {
                continue;
            }
            const auto em =
                static_cast<std::uint8_t>(std::lround(std::clamp(gain, 0.0F, 1.0F) * kByteMax));
            if (em == 0U)
            {
                continue;
            }
            any_lit = true;
            const std::size_t di = i * kRgbaChannels;
            mask->rgba[di] = em;
            mask->rgba[di + 1U] = em;
            mask->rgba[di + 2U] = em;
            constexpr std::size_t kAlphaChannelOffset = 3U;
            constexpr std::uint8_t kOpaqueAlpha = 255U;
            mask->rgba[di + kAlphaChannelOffset] = kOpaqueAlpha;
        }
        return any_lit ? mask : platform::media::TextureDecodeCache::ImagePtr{};
    }

    [[nodiscard]] bool ReadMaps(const MaterialView& channels, int width, int height,
                                Replacement& maps) const
    {
        maps.albedo = File(channels, MaterialAbi::kAlbedo);
        const auto* normal = File(channels, MaterialAbi::kNormal);
        const auto* orm = File(channels, MaterialAbi::kOrm);
        const auto* relief = File(channels, MaterialAbi::kHeight);
        const auto* emission = File(channels, MaterialAbi::kEmissive);
        const auto* palette = File(channels, MaterialAbi::kPaletteLut);
        maps.normal = ReadMap(normal, width, height);
        maps.orm = ReadMap(orm, width, height);
        maps.height = ReadMap(relief, width, height);
        maps.palette = ReadPalette(palette);
        maps.emission = ReadBrightmapMask(emission, width, height);
        return (!normal || maps.normal) && (!orm || maps.orm) && (!relief || maps.height) &&
               (!emission || maps.emission) && (!palette || maps.palette);
    }

    static constexpr int kScale = 4;
    static constexpr std::size_t kRgba = sizeof(std::uint32_t);

    struct Tile
    {
        int width;
        int height;
        const Source& info;
        std::span<const std::uint32_t> original;
        std::span<std::uint32_t> output;

        [[nodiscard]] bool Valid() const noexcept
        {
            constexpr auto max_dimension = std::numeric_limits<int>::max() / kScale;
            if (width <= 0 || height <= 0 || width > max_dimension || height > max_dimension)
            {
                return false;
            }
            const auto pixels =
                static_cast<std::uint64_t>(width) * static_cast<std::uint64_t>(height);
            return original.size() == pixels && output.size() == pixels * kScale * kScale;
        }

        [[nodiscard]] bool Item() const noexcept
        {
            constexpr int kItemExtent = 8;
            return info.item_key && width == kItemExtent && height == kItemExtent;
        }
    };

    static bool HasBinding(const MaterialView& channels) noexcept
    {
        return std::ranges::any_of(channels, [](const auto* image)
                                   { return image && image->state == MaterialAbi::kSet; });
    }

    bool WriteAlbedo(const Tile& tile, const Replacement& maps) const
    {
        const auto& [width, height, info, original, output] = tile;
        if (maps.albedo)
        {
            const auto image = ReadMap(maps.albedo, width, height);
            if (!image)
            {
                return false;
            }
            if (image->width == width)
            {
                NearestUpscale(static_cast<std::size_t>(width), image->rgba, output);
            }
            else
            {
                std::memcpy(output.data(), image->rgba.data(), output.size_bytes());
            }
        }
        else if (!maps.palette)
        {
            NearestUpscale(static_cast<std::size_t>(width), core::hash::AsBytes(original), output);
            if (info.companion_only)
            {
                *info.companion_only = true;
            }
        }
        return ResolvePalette(info, maps, width, output);
    }

    Image LegacyMasks(const Tile& tile, const MaterialView& channels, Replacement& maps) const
    {
        if (!maps.albedo || !maps.albedo->path.starts_with("media/render/"))
        {
            return {};
        }
        const auto& [width, height, info, original, output] = tile;
        const auto& pack = *maps.albedo->archive;
        std::string_view name = maps.albedo->path;
        name.remove_prefix(std::string_view("media/render/").size());
        name = name.substr(0, name.rfind('.'));
        if (!channels[MaterialAbi::kEmissive] && info.authored_brightmap != nullptr)
        {
            maps.emission = ReadMask(pack, "brightmaps", width, height, name);
            if (!maps.emission)
            {
                maps.emission = BuildSpectralFallbackMask(width, height, original, name);
            }
        }
        return ReadMask(pack, "coverage", width * kScale, height * kScale, name);
    }

    bool ApplyMaterial(const Tile& tile, const MaterialView& channels) const
    {
        Replacement maps;
        if (!HasBinding(channels) || !ReadMaps(channels, tile.width, tile.height, maps))
        {
            return false;
        }
        const auto coverage = LegacyMasks(tile, channels, maps);
        if (!WriteAlbedo(tile, maps))
        {
            return false;
        }
        WriteMaps(tile.info, channels, maps, tile.width, tile.height);
        RestoreCoverage(static_cast<std::size_t>(tile.width), tile.original, tile.output,
                        maps.emission.get(), coverage.get());
        return true;
    }

public:
    [[nodiscard]] bool NeedsCellTextures() const noexcept override
    {
        return !m_vanilla && (m_assets.HasTextures() || !m_dump.empty());
    }

    [[nodiscard]] bool MayOverrideSize(int width, int height) const noexcept override
    {
        return !m_dump.empty() || m_assets.MayOverrideSize(width, height);
    }

    [[nodiscard]] bool MatchesMaterial(const Source& info) const noexcept override
    {
        if (!m_dump.empty() || (info.item_key && m_assets.HasIcons()))
        {
            return !m_vanilla;
        }
        return HasBinding(m_assets.Resolve({info.width, info.height, info.rgba_hash,
                                            info.raw_vram_hash, info.area, info.surface}));
    }

    [[nodiscard]] bool ConsumePausedReplay() noexcept override
    {
        return m_paused_replay && m_paused_replay->load(std::memory_order_acquire) &&
               m_paused_replay->exchange(false, std::memory_order_acq_rel);
    }

    bool Resolve(int width, int height, const platform::gfx::TextureSourceInfo& info,
                 std::span<const std::uint32_t> original, std::span<std::uint32_t> output) override
    {
        ClearResolveOutputs(info);
        const bool resolved = ResolveTile({width, height, info, original, output});
        auto pending = std::move(m_pending);
        if (pending)
        {
            pending->Complete(false);
        }
        if (info.pending)
        {
            *info.pending = std::move(pending);
        }
        return resolved;
    }

private:
    bool ResolveTile(const Tile& tile)
    {
        const auto& [width, height, info, original, output] = tile;
        if (!NeedsCellTextures() || !tile.Valid())
        {
            return false;
        }
        const auto data = core::hash::AsBytes(original);
        const auto painted = !m_dump.empty() || m_features.painted ? core::hash::Fnv1a64(data) : 0U;
        if (!m_dump.empty())
        {
            const auto id = std::format("{}x{}-{:016x}", width, height, painted);
            const auto raw = info.raw_vram_hash == 0U ? std::string{}
                                                      : std::format("tex-{}x{}-{:016x}", width,
                                                                    height, info.raw_vram_hash);
            Capture(id, raw, data, width, height, info);
        }
        if (tile.Item() && ResolveItem(info.item_key, output))
        {
            return true;
        }
        return ApplyMaterial(tile, m_assets.Resolve({width, height, painted, info.raw_vram_hash,
                                                     info.area, info.surface}));
    }

    [[nodiscard]] static bool HasValidPngSignature(std::string_view path,
                                                   std::span<const std::uint8_t> raw) noexcept
    {
        if (path.starts_with("media/render/") || path.starts_with("assets/"))
        {
            return true;
        }
        constexpr std::string_view kPNGSignature = "\x89PNG\r\n\x1a\n";
        return raw.size() >= kPNGSignature.size() &&
               std::memcmp(raw.data(), kPNGSignature.data(), kPNGSignature.size()) == 0;
    }

    [[nodiscard]] static std::optional<std::vector<std::uint8_t>>
    ReadEncodedTexture(const PackArchive& pack, std::string_view path)
    {
        const auto encoded = pack.ReadAll(path);
        if (!encoded)
        {
            return std::nullopt;
        }
        const std::span<const std::uint8_t> raw(
            reinterpret_cast<const std::uint8_t*>(encoded->data()), encoded->size());
        if (!HasValidPngSignature(path, raw))
        {
            return std::nullopt;
        }
        return std::vector<std::uint8_t>(raw.begin(), raw.end());
    }

    [[nodiscard]] bool QueueImage(const PackArchive& pack, std::string_view path,
                                  const platform::media::ImageDecodeLimits& limits) const
    {
        auto archive = m_assets.Retain(pack);
        if (!archive)
        {
            return false;
        }
        if (!m_pending)
        {
            m_pending = std::make_shared<platform::gfx::TextureUpdate>(m_paused_replay);
        }
        m_pending->pending.fetch_add(1U, std::memory_order_relaxed);
        (void)m_decode_cache->DecodeTextureAsync(
            m_image_key, [archive = std::move(archive), key = std::string(path)]()
            { return ReadEncodedTexture(*archive, key); }, limits, core::jobs::TaskPriority::Normal,
            [weak = std::weak_ptr(m_pending)](bool published)
            {
                if (auto update = weak.lock())
                {
                    update->Complete(published);
                }
            });
        return true;
    }

    [[nodiscard]] Image ReadImage(const PackArchive& pack, std::string_view path,
                                  const platform::media::ImageDecodeLimits& limits = {}) const
    {
        if (m_decode_cache)
        {
            // Mounted archives are immutable and remain alive for this publication.
            // A rejected decode under tighter limits must not hide a valid larger map.
            m_image_key.clear();
            std::format_to(std::back_inserter(m_image_key), "{}:{}:{}:{}:{}:{}",
                           static_cast<const void*>(&pack), limits.max_width, limits.max_height,
                           limits.max_pixels, limits.max_workbuf_bytes, path);
            if (const auto cached = m_decode_cache->TryGet(m_image_key))
            {
                return cached;
            }
            if (m_async_decode && QueueImage(pack, path, limits))
            {
                return {};
            }
        }
        const auto encoded = ReadEncodedTexture(pack, path);
        if (!encoded)
        {
            return {};
        }
        if (m_decode_cache)
        {
            return m_decode_cache->DecodeOrGet(m_image_key, *encoded, limits);
        }
        auto decoded = platform::media::DecodeRgba(*encoded, limits);
        return decoded ? std::make_shared<platform::media::DecodedImage>(std::move(*decoded))
                       : nullptr;
    }

    [[nodiscard]] bool ResolveItem(std::uint16_t key, std::span<std::uint32_t> output)
    {
        constexpr int kExtent = 32;
        constexpr unsigned kByteBits = 8;
        const auto path =
            std::format("media/items/{}/{}.png", static_cast<unsigned>(key) >> kByteBits,
                        static_cast<unsigned>(key) & 0xFFU);
        const auto* pack = m_assets.Icon(path);
        if (!pack)
        {
            return false;
        }
        const auto image = ReadImage(*pack, path, {.max_width = kExtent, .max_height = kExtent});
        if (!image || image->width != kExtent || image->height != kExtent ||
            image->rgba.size() != output.size_bytes())
        {
            return false;
        }
        // These opaque SPRT_8 draws own their silhouettes. A zero PS1 word is transparent.
        std::memcpy(output.data(), image->rgba.data(), image->rgba.size());
        for (auto& sample : output)
        {
            sample = (sample & kStp) != 0U ? sample | ~kRgb : 0U;
        }
        if (!m_reported_item)
        {
            core::Log::Info("disc", "Using item icon {}", path);
            m_reported_item = true;
        }
        return true;
    }

    static void NearestUpscale(std::size_t pitch, std::span<const std::uint8_t> original,
                               std::span<std::uint32_t> output) noexcept
    {
        if (pitch == 0U)
        {
            return;
        }
        const std::size_t height = original.size() / (pitch * kRgba);
        const std::size_t out_pitch = pitch * kScale;
        const std::size_t out_row_bytes = out_pitch * sizeof(std::uint32_t);
        for (std::size_t sy = 0; sy < height; ++sy)
        {
            const auto* const src_row = original.data() + (sy * pitch * kRgba);
            std::uint32_t* const dst_row0 = output.data() + (sy * kScale * out_pitch);
            for (std::size_t sx = 0; sx < pitch; ++sx)
            {
                std::uint32_t px;
                std::memcpy(&px, src_row + sx * kRgba, kRgba);
                std::uint32_t* const cell = dst_row0 + (sx * kScale);
                for (std::size_t rx = 0; rx < kScale; ++rx)
                {
                    cell[rx] = px;
                }
            }
            for (std::size_t ry = 1; ry < kScale; ++ry)
            {
                std::memcpy(dst_row0 + (ry * out_pitch), dst_row0, out_row_bytes);
            }
        }
    }

    static void ExpandMapToScaled(const platform::media::DecodedImage& img, int width, int height,
                                  std::vector<std::uint32_t>& out)
    {
        const auto out_w = static_cast<std::size_t>(width) * kScale;
        const auto out_h = static_cast<std::size_t>(height) * kScale;
        out.resize(out_w * out_h);
        if (img.width == width * kScale && img.height == height * kScale)
        {
            std::memcpy(out.data(), img.rgba.data(), out.size() * sizeof(std::uint32_t));
            return;
        }
        NearestUpscale(static_cast<std::size_t>(width), img.rgba, out);
    }

    [[nodiscard]] Image ReadBrightmapMask(const MaterialImage* file, int width, int height) const
    {
        auto image = ReadMap(file, width, height);
        if (!image || image->width == width)
        {
            return image;
        }
        constexpr std::size_t kRgbaChannels = 4U;
        auto down = std::make_shared<platform::media::DecodedImage>();
        down->width = width;
        down->height = height;
        down->rgba.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) *
                          kRgbaChannels);
        const auto src_pitch = static_cast<std::size_t>(image->width);
        constexpr std::size_t kHalfScale = kScale / 2U;
        for (int y = 0; y < height; ++y)
        {
            for (int x = 0; x < width; ++x)
            {
                const std::size_t sy = (static_cast<std::size_t>(y) * kScale) + kHalfScale;
                const std::size_t sx = (static_cast<std::size_t>(x) * kScale) + kHalfScale;
                const std::size_t si = ((sy * src_pitch) + sx) * kRgbaChannels;
                const std::size_t di =
                    ((static_cast<std::size_t>(y) * static_cast<std::size_t>(width)) +
                     static_cast<std::size_t>(x)) *
                    kRgbaChannels;
                std::memcpy(down->rgba.data() + di, image->rgba.data() + si, kRgbaChannels);
            }
        }
        return down;
    }

    [[nodiscard]] platform::media::TextureDecodeCache::ImagePtr ReadMask(const PackArchive& pack,
                                                                         std::string_view folder,
                                                                         int width, int height,
                                                                         std::string_view id) const
    {
        const auto path = std::format("media/{}/{}.png", folder, id);
        if (!pack.FileSize(path))
        {
            return {};
        }
        auto image = ReadImage(pack, path, {.max_width = width, .max_height = height});
        if (!image)
        {
            return {};
        }
        if (image->width != width || image->height != height)
        {
            core::Log::Warn("disc", "Invalid mask {}, expected {}x{}, using default", path, width,
                            height);
            return {};
        }
        return image;
    }

    static void RestoreCoverage(std::size_t pitch, std::span<const std::uint32_t> original,
                                std::span<std::uint32_t> output,
                                const platform::media::DecodedImage* mask,
                                const platform::media::DecodedImage* coverage)
    {
        if (pitch == 0U)
        {
            return;
        }
        constexpr std::size_t kRgbaChannels = 4;
        const std::size_t height = original.size() / pitch;
        const std::size_t out_pitch = pitch * kScale;
        const std::uint8_t* const mask_rgba = mask != nullptr ? mask->rgba.data() : nullptr;
        const std::uint8_t* const cov_rgba = coverage != nullptr ? coverage->rgba.data() : nullptr;
        std::uint32_t* const out_data = output.data();
        for (std::size_t sy = 0; sy < height; ++sy)
        {
            const std::size_t src_row_base = sy * pitch;
            const std::size_t dst_row_base = sy * kScale * out_pitch;
            for (std::size_t sx = 0; sx < pitch; ++sx)
            {
                const std::size_t i = src_row_base + sx;
                const std::uint32_t pixel = original[i];
                const std::uint32_t alpha =
                    mask_rgba != nullptr ? BrightmapAlpha(pixel, mask_rgba[i * kRgbaChannels])
                                         : (pixel & ~kRgb);
                const std::size_t offset = dst_row_base + (sx * kScale);
                if (cov_rgba != nullptr)
                {
                    for (std::size_t row = 0; row < kScale; ++row)
                    {
                        const std::size_t start = offset + (row * out_pitch);
                        for (std::size_t x = 0; x < kScale; ++x)
                        {
                            const std::uint8_t visible = cov_rgba[(start + x) * kRgbaChannels];
                            out_data[start + x] =
                                CoveredSample(out_data[start + x], alpha, visible);
                        }
                    }
                }
                else if (pixel == 0U)
                {
                    for (std::size_t row = 0; row < kScale; ++row)
                    {
                        std::memset(out_data + offset + (row * out_pitch), 0,
                                    kScale * sizeof(std::uint32_t));
                    }
                }
                else
                {
                    for (std::size_t row = 0; row < kScale; ++row)
                    {
                        std::uint32_t* const tile = out_data + offset + (row * out_pitch);
                        for (std::size_t x = 0; x < kScale; ++x)
                        {
                            tile[x] = (tile[x] & kRgb) | alpha;
                        }
                    }
                }
            }
        }
    }

    void Capture(std::string_view id, std::string_view raw_id, std::span<const std::uint8_t> data,
                 int width, int height, const platform::gfx::TextureSourceInfo& info)
    {
        if (m_dump.empty() || data.size() > m_remaining)
        {
            return;
        }
        const auto file = m_dump / std::format("{}.bin", id);
        std::error_code ec;
        if (!std::filesystem::exists(file, ec) && !ec && core::fs::WriteFileAtomic(file, data))
        {
            m_remaining -= data.size();
            const std::string sidecar =
                std::format(
                    R"({{"id":"{}","raw_id":"{}","width":{},"height":{},"page_x":{},"page_y":{},"bpp":{},"clut":{}}})",
                    id, raw_id, width, height, info.page_x, info.page_y, info.bpp, info.clut) +
                "\n";
            const auto meta = m_dump / std::format("{}.json", id);
            (void)core::fs::WriteFileAtomic(
                meta, std::span<const std::uint8_t>(
                          reinterpret_cast<const std::uint8_t*>(sidecar.data()), sidecar.size()));
        }
    }

    PresentationAssets m_assets;
    std::size_t m_base_count = 0U;
    SpriteExtensionRegistry m_sprite_ext;
    std::vector<std::filesystem::path> m_base_paths;
    std::vector<std::filesystem::path> m_mod_paths;
    std::shared_ptr<platform::media::TextureDecodeCache> m_decode_cache;
    mutable std::string m_image_key;
    mutable std::shared_ptr<platform::gfx::TextureUpdate> m_pending;
    std::shared_ptr<std::atomic_bool> m_paused_replay;
    std::filesystem::path m_dump;
    static constexpr std::size_t kCaptureBudget = 256UZ * 1024 * 1024;
    std::size_t m_remaining = kCaptureBudget;
    bool m_vanilla = false;
    bool m_async_decode = false;
    OffsetTable m_offsets;
    bool m_reported_item = false;
};
}

std::unique_ptr<platform::gfx::ITextureSource>
CreateTextureSource(const Options& options, bool use_decode_cache,
                    std::span<const std::filesystem::path> mod_packs)
{
    return std::make_unique<TexturePack>(options, use_decode_cache, mod_packs);
}

bool InstallTextures(const Options& options, const Settings* settings, DiskWorker* worker,
                     std::span<const std::filesystem::path> mod_packs)
{
    if (options.vanilla)
    {
        platform::gfx::SetTextureSource(nullptr);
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
    platform::gfx::SetTextureSource(CreateTextureSource(options, use_cache, mod_packs));
    return true;
}
}
