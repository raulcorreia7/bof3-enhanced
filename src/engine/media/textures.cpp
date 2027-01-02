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
#include "engine/media/sprite_extensions.h"
#include "engine/media/texture_decode_cache.h"
#include "engine/platform/video/render_overrides.h"
#include "engine/platform/video/texture_source.h"
#include "engine/platform/window/host.h"
#include "engine/settings/options.h"

#include <algorithm>
#include <ankerl/unordered_dense.h>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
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

// m_files string_views alias immutable PackArchive storage held in m_archives.
class TextureIndex
{
public:
    void Mount(const std::shared_ptr<const PackArchive>& archive)
    {
        if (!ScanFolders(archive))
        {
            return;
        }
        m_archives.push_back(archive);
        for (const auto file : archive->Files())
        {
            MountFile(file, archive.get());
        }
    }

    [[nodiscard]] bool HasRaw() const noexcept { return m_raw; }

    [[nodiscard]] bool HasIcons() const noexcept { return m_icons; }

    [[nodiscard]] bool HasCompanions() const noexcept { return m_companions; }

    [[nodiscard]] bool Empty() const noexcept
    {
        return m_files.empty() && (!m_render_toml || *m_render_toml == nullptr);
    }

    [[nodiscard]] const PackArchive* RenderOverridesPack(const TextureIndex* base = nullptr) const
    {
        if (m_render_toml.has_value())
        {
            return *m_render_toml;
        }
        return base != nullptr ? base->RenderOverridesPack() : nullptr;
    }

    [[nodiscard]] const PackArchive* Resolve(std::string_view path,
                                             const TextureIndex* base = nullptr) const
    {
        if (const auto it = m_files.find(path); it != m_files.end())
        {
            return it->second;
        }
        if (!base ||
            (!m_hidden.empty() && (IsHidden(path.substr(0, path.rfind('/') + 1)) ||
                                   (path.starts_with("media/items/") && IsHidden("media/items/")))))
        {
            return nullptr;
        }
        return base->Resolve(path);
    }

    [[nodiscard]] std::shared_ptr<const PackArchive>
    FindOwningArchive(const PackArchive* pack) const noexcept
    {
        for (const auto& archive : m_archives)
        {
            if (archive.get() == pack)
            {
                return archive;
            }
        }
        return nullptr;
    }

private:
    bool ScanFolders(const std::shared_ptr<const PackArchive>& archive)
    {
        static constexpr std::array<std::string_view, 6> kFolders = {{
            "media/render",
            "media/items",
            "media/normals",
            "media/orm",
            "media/emissive",
            "media/brightmaps",
        }};
        bool has_any = false;
        for (const auto folder : kFolders)
        {
            const auto entry = archive->Find(folder);
            if (entry == PackEntry::Hidden || entry == PackEntry::File)
            {
                Hide(std::string(folder) + "/");
            }
            else if (entry == PackEntry::Directory)
            {
                has_any = true;
            }
        }
        const auto render_toml_entry = archive->Find(kRenderSettingsPath);
        if (render_toml_entry == PackEntry::File)
        {
            m_render_toml = archive.get();
            has_any = true;
        }
        else if (render_toml_entry == PackEntry::Hidden)
        {
            m_render_toml = nullptr;
        }
        return has_any;
    }

    void MountFile(std::string_view file, const PackArchive* archive)
    {
        if (file.starts_with("media/render/"))
        {
            Claim(file, std::string_view("media/render/").size(), archive);
            m_companions |= IsCompanionBrightmapFilename(file);
            m_raw |= file.ends_with(".rgba");
            return;
        }
        if (file.starts_with("media/items/"))
        {
            ClaimItem(file, archive);
            return;
        }
        static constexpr std::array<std::string_view, 4> kCompanionPrefixes = {{
            "media/normals/",
            "media/orm/",
            "media/emissive/",
            "media/brightmaps/",
        }};
        for (const auto prefix : kCompanionPrefixes)
        {
            if (file.starts_with(prefix))
            {
                Claim(file, prefix.size(), archive);
                m_companions = true;
                return;
            }
        }
    }

    void ClaimItem(std::string_view file, const PackArchive* archive)
    {
        const auto category = file.find('/', std::string_view("media/items/").size());
        if (category == std::string_view::npos)
        {
            Hide(std::string(file) + "/");
        }
        else
        {
            Claim(file, category + 1, archive);
            m_icons = true;
        }
    }

    // Later directories or files shadow earlier PackSet entries.
    void Claim(std::string_view file, std::size_t start, const PackArchive* archive)
    {
        const auto split = file.find('/', start);
        m_files[file.substr(0, split)] = split == std::string_view::npos ? archive : nullptr;
    }

    [[nodiscard]] bool IsHidden(std::string_view prefix) const noexcept
    {
        return std::ranges::find(m_hidden, prefix) != m_hidden.end();
    }

    void Hide(std::string_view prefix)
    {
        for (auto it = m_files.begin(); it != m_files.end();)
        {
            if (it->first.starts_with(prefix))
            {
                it = m_files.erase(it);
            }
            else
            {
                ++it;
            }
        }
        if (!IsHidden(prefix))
        {
            m_hidden.emplace_back(prefix);
        }
    }

    std::vector<std::shared_ptr<const PackArchive>> m_archives;
    ankerl::unordered_dense::map<std::string_view, const PackArchive*> m_files;
    std::vector<std::string> m_hidden;
    std::optional<const PackArchive*> m_render_toml;
    bool m_raw = false;
    bool m_icons = false;
    bool m_companions = false;
};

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
        if (options.pack_files)
        {
            for (const auto& archive : options.pack_files->Archives())
            {
                MountBase(archive);
            }
        }
        else
        {
            for (const auto& path : options.packs)
            {
                if (auto archive = PackArchive::Open(path))
                {
                    MountBase(std::move(archive));
                }
            }
        }
        if (!SetModPacks(mod_packs))
        {
            ApplyPackRenderOverrides();
        }
    }

    [[nodiscard]] std::optional<std::string> ReadRenderOverridesTOML() const override
    {
        const PackArchive* pack = m_mods.RenderOverridesPack(&m_base);
        if (!pack)
        {
            return std::nullopt;
        }
        const auto bytes = pack->ReadAll(kRenderSettingsPath);
        if (!bytes || bytes->empty())
        {
            return std::nullopt;
        }
        return std::string(reinterpret_cast<const char*>(bytes->data()), bytes->size());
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

    [[nodiscard]] bool HasItemIcons() const noexcept override
    {
        return m_mods.HasIcons() || m_base.HasIcons();
    }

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
        std::vector<std::filesystem::path> next(packs.begin(), packs.end());
        if (m_vanilla || next == m_mod_paths)
        {
            return false;
        }
        m_mod_paths = std::move(next);
        m_mods = {};
        m_sprite_ext.Clear();
        for (const auto& base_archive : m_base_ext_archives)
        {
            m_sprite_ext.MountArchive(base_archive);
        }
        for (const auto& path : m_mod_paths)
        {
            if (auto archive = core::fs::IsDirectory(path) ? PackArchive::OpenDirectory(path)
                                                           : PackArchive::Open(path))
            {
                std::shared_ptr<const PackArchive> shared(std::move(archive));
                m_sprite_ext.MountArchive(shared);
                m_mods.Mount(std::move(shared));
            }
            else
            {
                core::Log::Warn("disc", "Skipped mod texture pack '{}': failed pack validation",
                                core::fs::PathUTF8(path));
            }
        }
        if (m_decode_cache)
        {
            m_decode_cache->Clear();
        }
        m_reported = false;
        m_reported_item = false;
        ApplyPackRenderOverrides();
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

    static void
    WriteCompanionOutputs(const platform::gfx::TextureSourceInfo& info,
                          const platform::media::TextureDecodeCache::ImagePtr& mask,
                          const platform::media::TextureDecodeCache::ImagePtr& normal_img,
                          const platform::media::TextureDecodeCache::ImagePtr& orm_img, int width,
                          int height)
    {
        if (info.authored_brightmap != nullptr)
        {
            *info.authored_brightmap = mask != nullptr;
        }
        if (normal_img && info.normal_rgba != nullptr)
        {
            ExpandMapToScaled(*normal_img, width, height, *info.normal_rgba);
            if (info.has_normal != nullptr)
            {
                *info.has_normal = true;
            }
        }
        if (orm_img && info.orm_rgba != nullptr)
        {
            ExpandMapToScaled(*orm_img, width, height, *info.orm_rgba);
            if (info.has_orm != nullptr)
            {
                *info.has_orm = true;
            }
        }
    }

    [[nodiscard]] std::tuple<const PackArchive*, std::string, std::string_view>
    FindAlbedoPack(std::string_view id, std::string_view raw_id) const
    {
        auto [pack, path] = RenderFile(id);
        std::string_view chosen_id = id;
        if (!pack && !raw_id.empty())
        {
            auto [raw_pack, raw_path] = RenderFile(raw_id);
            if (raw_pack)
            {
                pack = raw_pack;
                path = std::move(raw_path);
                chosen_id = raw_id;
            }
        }
        return {pack, std::move(path), chosen_id};
    }

    [[nodiscard]] platform::media::TextureDecodeCache::ImagePtr
    ResolveMaskLayers(const PackArchive* pack, bool has_albedo,
                      const platform::gfx::TextureSourceInfo& info, int width, int height,
                      std::string_view id, std::string_view raw_id,
                      std::string_view chosen_id) const
    {
        const bool want_mask = (info.authored_brightmap != nullptr) || !has_albedo;
        platform::media::TextureDecodeCache::ImagePtr mask;
        if (has_albedo && info.authored_brightmap != nullptr)
        {
            mask = ReadMask(*pack, "brightmaps", width, height, chosen_id);
        }
        if (!mask && want_mask)
        {
            mask = ResolveCompanionMask("emissive", width, height, id, raw_id);
        }
        if (!mask && want_mask)
        {
            mask = ResolveCompanionMask("render", width, height, id, raw_id);
        }
        return mask;
    }

    [[nodiscard]] bool ResolveAlbedo(const PackArchive* pack, std::string_view path,
                                     std::string_view chosen_id, int width, int height,
                                     std::span<std::uint32_t> output) const
    {
        if (pack == nullptr)
        {
            return true;
        }
        return path.ends_with(".rgba") ? ResolveRawRgba(*pack, path, chosen_id, output)
                                       : ResolvePNG(*pack, width, height, path, output);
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

    [[nodiscard]] platform::media::TextureDecodeCache::ImagePtr
    ResolveOptionalCompanion(std::string_view folder, bool requested, int width, int height,
                             std::string_view id, std::string_view raw_id) const
    {
        if (!requested)
        {
            return nullptr;
        }
        return ResolveCompanionMap(folder, width, height, id, raw_id);
    }

    [[nodiscard]] bool ResolveCompanionsAndCoverage(const PackArchive* pack, int width, int height,
                                                    const platform::gfx::TextureSourceInfo& info,
                                                    std::string_view id, std::string_view raw_id,
                                                    std::string_view chosen_id,
                                                    std::span<const std::uint32_t> original,
                                                    std::span<std::uint32_t> output) const
    {
        const bool has_albedo = pack != nullptr;
        auto mask = ResolveMaskLayers(pack, has_albedo, info, width, height, id, raw_id, chosen_id);
        if (!mask && info.authored_brightmap != nullptr)
        {
            mask = BuildSpectralFallbackMask(width, height, original, chosen_id);
        }
        const auto normal_img = ResolveOptionalCompanion(
            "normals", info.normal_rgba != nullptr || !has_albedo, width, height, id, raw_id);
        const auto orm_img = ResolveOptionalCompanion(
            "orm", info.orm_rgba != nullptr || !has_albedo, width, height, id, raw_id);
        if (!has_albedo)
        {
            if (!mask && !normal_img && !orm_img)
            {
                return false;
            }
            NearestUpscale(static_cast<std::size_t>(width), original, output);
            if (info.companion_only != nullptr)
            {
                *info.companion_only = true;
            }
        }
        WriteCompanionOutputs(info, mask, normal_img, orm_img, width, height);
        const auto coverage =
            has_albedo ? ReadMask(*pack, "coverage", width * kScale, height * kScale, chosen_id)
                       : nullptr;
        RestoreCoverage(static_cast<std::size_t>(width), original, output, mask.get(),
                        coverage.get());
        return true;
    }

    [[nodiscard]] bool NeedsCellTextures() const noexcept override
    {
        return !m_base.Empty() || !m_mods.Empty() || !m_dump.empty();
    }

    bool Resolve(int width, int height, const platform::gfx::TextureSourceInfo& info,
                 std::span<const std::uint32_t> original, std::span<std::uint32_t> output) override
    {
        ClearResolveOutputs(info);
        if (!NeedsCellTextures())
        {
            return false;
        }
        const std::span<const std::uint8_t> data(
            reinterpret_cast<const std::uint8_t*>(original.data()), original.size_bytes());
        const auto id = std::format("{}x{}-{:016x}", width, height, core::hash::Fnv1a64(data));
        const std::string raw_id =
            info.raw_vram_hash != 0U
                ? std::format("tex-{}x{}-{:016x}", width, height, info.raw_vram_hash)
                : std::string{};
        Capture(id, raw_id, data, width, height, info);
        if (m_base.Empty() && m_mods.Empty())
        {
            return false;
        }
        constexpr int kItemExtent = 8;
        if (info.item_key && width == kItemExtent && height == kItemExtent &&
            ResolveItem(info.item_key, output))
        {
            return true;
        }
        const auto [pack, path, chosen_id] = FindAlbedoPack(id, raw_id);
        if (!ResolveAlbedo(pack, path, chosen_id, width, height, output) ||
            !ResolveCompanionsAndCoverage(pack, width, height, info, id, raw_id, chosen_id,
                                          original, output))
        {
            return false;
        }
        if (pack != nullptr && !m_reported)
        {
            core::Log::Info("disc", "Using replacement texture {}", path);
            m_reported = true;
        }
        return true;
    }

private:
    static constexpr int kScale = 4;

    [[nodiscard]] std::pair<const PackArchive*, std::string> RenderFile(std::string_view id) const
    {
        if (m_base.HasRaw() || m_mods.HasRaw())
        {
            auto path = std::format("media/render/{}.rgba", id);
            if (const auto* pack = m_mods.Resolve(path, &m_base))
            {
                return {pack, std::move(path)};
            }
        }
        auto path = std::format("media/render/{}.png", id);
        return {m_mods.Resolve(path, &m_base), std::move(path)};
    }

    void MountBase(const std::shared_ptr<const PackArchive>& archive)
    {
        if (archive->Find("media/motion/offsets.v1") == PackEntry::File)
        {
            m_offsets = ReadOffsets(*archive);
        }
        if (archive->Find("media/sprite_extensions") == PackEntry::Directory)
        {
            m_base_ext_archives.push_back(archive);
            m_sprite_ext.MountArchive(archive);
        }
        m_base.Mount(archive);
    }

    [[nodiscard]] static bool ResolveRawRgba(const PackArchive& pack, std::string_view path,
                                             std::string_view id, std::span<std::uint32_t> output)
    {
        const auto bytes = pack.ReadAll(path, output.size_bytes());
        if (!bytes || bytes->size() != output.size_bytes())
        {
            core::Log::Error("disc", "Invalid texture {}, using native scaler", id);
            return false;
        }
        std::memcpy(output.data(), bytes->data(), bytes->size());
        return true;
    }

    [[nodiscard]] std::shared_ptr<const PackArchive>
    KeepArchiveAlive(const PackArchive& pack) const noexcept
    {
        if (auto owned = m_mods.FindOwningArchive(&pack))
        {
            return owned;
        }
        return m_base.FindOwningArchive(&pack);
    }

    [[nodiscard]] static bool HasValidPngSignature(std::string_view path,
                                                   std::span<const std::uint8_t> raw) noexcept
    {
        if (path.starts_with("media/render/"))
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

    [[nodiscard]] platform::media::TextureDecodeCache::ImagePtr
    ReadImage(const PackArchive& pack, std::string_view path,
              const platform::media::ImageDecodeLimits& limits = {}) const
    {
        if (m_decode_cache)
        {
            if (const auto cached = m_decode_cache->TryGet(path))
            {
                return cached;
            }
            if (m_async_decode)
            {
                if (auto archive = KeepArchiveAlive(pack))
                {
                    (void)m_decode_cache->DecodeTextureAsync(
                        std::string(path), [archive = std::move(archive), key = std::string(path)]()
                        { return ReadEncodedTexture(*archive, key); }, limits);
                    return {};
                }
            }
        }
        const auto encoded = ReadEncodedTexture(pack, path);
        if (!encoded)
        {
            return {};
        }
        if (m_decode_cache)
        {
            return m_decode_cache->DecodeOrGet(path, *encoded, limits);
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
        const auto* pack = m_mods.Resolve(path, &m_base);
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

    void ApplyPackRenderOverrides() const
    {
        platform::gfx::RenderOverrides parsed;
        if (const auto toml = ReadRenderOverridesTOML();
            toml && !platform::gfx::ParseRenderOverridesTOML(*toml, parsed))
        {
            core::Log::Warn("disc", "Failed to parse media/materials/render.toml");
        }
        platform::gfx::SetPackRenderOverrides(parsed);
    }

    [[nodiscard]] platform::media::TextureDecodeCache::ImagePtr
    ResolveCompanionMaskForKey(std::string_view folder, int width, int height,
                               std::string_view key) const
    {
        for (const auto suffix : kBrightmapSuffixes)
        {
            if (folder == "render" && suffix.empty())
            {
                continue;
            }
            const auto path = std::format("media/{}/{}{}.png", folder, key, suffix);
            const PackArchive* pack = m_mods.Resolve(path, &m_base);
            if (pack == nullptr)
            {
                continue;
            }
            if (auto img = ReadBrightmapMask(*pack, path, width, height))
            {
                return img;
            }
        }
        return {};
    }

    template <typename KeyResolver>
    [[nodiscard]] platform::media::TextureDecodeCache::ImagePtr
    ResolveCompanionAsset(std::string_view folder, int width, int height, std::string_view id,
                          std::string_view raw_id, KeyResolver&& resolve_key) const
    {
        if (!m_base.HasCompanions() && !m_mods.HasCompanions())
        {
            return {};
        }
        if (auto img = resolve_key(folder, width, height, id))
        {
            return img;
        }
        return raw_id.empty() ? nullptr : resolve_key(folder, width, height, raw_id);
    }

    [[nodiscard]] platform::media::TextureDecodeCache::ImagePtr
    ResolveCompanionMask(std::string_view folder, int width, int height, std::string_view id,
                         std::string_view raw_id) const
    {
        return ResolveCompanionAsset(folder, width, height, id, raw_id,
                                     [this](std::string_view f, int w, int h, std::string_view key)
                                     { return ResolveCompanionMaskForKey(f, w, h, key); });
    }

    [[nodiscard]] platform::media::TextureDecodeCache::ImagePtr
    ResolveCompanionMapForKey(std::string_view folder, int width, int height,
                              std::string_view key) const
    {
        const auto path = std::format("media/{}/{}.png", folder, key);
        const PackArchive* pack = m_mods.Resolve(path, &m_base);
        if (pack == nullptr)
        {
            return {};
        }
        const int max_w = width * kScale;
        const int max_h = height * kScale;
        auto image = ReadImage(*pack, path, {.max_width = max_w, .max_height = max_h});
        if (!image)
        {
            return {};
        }
        const bool native_ok = image->width == width && image->height == height;
        const bool scaled_ok = image->width == max_w && image->height == max_h;
        if (!native_ok && !scaled_ok)
        {
            core::Log::Warn("disc", "Invalid companion map {}, expected {}x{} or {}x{}", path,
                            width, height, max_w, max_h);
            return {};
        }
        return image;
    }

    [[nodiscard]] platform::media::TextureDecodeCache::ImagePtr
    ResolveCompanionMap(std::string_view folder, int width, int height, std::string_view id,
                        std::string_view raw_id) const
    {
        return ResolveCompanionAsset(folder, width, height, id, raw_id,
                                     [this](std::string_view f, int w, int h, std::string_view key)
                                     { return ResolveCompanionMapForKey(f, w, h, key); });
    }

    static void NearestUpscale(std::size_t pitch, std::span<const std::uint32_t> original,
                               std::span<std::uint32_t> output) noexcept
    {
        if (pitch == 0U)
        {
            return;
        }
        const std::size_t height = original.size() / pitch;
        const std::size_t out_pitch = pitch * kScale;
        const std::size_t out_row_bytes = out_pitch * sizeof(std::uint32_t);
        for (std::size_t sy = 0; sy < height; ++sy)
        {
            const std::uint32_t* const src_row = original.data() + (sy * pitch);
            std::uint32_t* const dst_row0 = output.data() + (sy * kScale * out_pitch);
            for (std::size_t sx = 0; sx < pitch; ++sx)
            {
                const std::uint32_t px = src_row[sx];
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
        const auto* src = reinterpret_cast<const std::uint32_t*>(img.rgba.data());
        NearestUpscale(static_cast<std::size_t>(width),
                       std::span<const std::uint32_t>(src, static_cast<std::size_t>(width) *
                                                               static_cast<std::size_t>(height)),
                       out);
    }

    [[nodiscard]] platform::media::TextureDecodeCache::ImagePtr
    ReadBrightmapMask(const PackArchive& pack, std::string_view path, int width, int height) const
    {
        if (!pack.FileSize(path))
        {
            return {};
        }
        const int max_w = width * kScale;
        const int max_h = height * kScale;
        auto image = ReadImage(pack, path, {.max_width = max_w, .max_height = max_h});
        if (!image)
        {
            return {};
        }
        if (image->width == width && image->height == height)
        {
            return image;
        }
        if (image->width != max_w || image->height != max_h)
        {
            core::Log::Warn("disc", "Invalid brightmap {}, expected {}x{} or {}x{}", path, width,
                            height, max_w, max_h);
            return {};
        }
        constexpr std::size_t kRgbaChannels = 4U;
        auto down = std::make_shared<platform::media::DecodedImage>();
        down->width = width;
        down->height = height;
        down->rgba.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) *
                          kRgbaChannels);
        const auto src_pitch = static_cast<std::size_t>(max_w);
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

    [[nodiscard]] bool ResolvePNG(const PackArchive& pack, int width, int height,
                                  std::string_view path, std::span<std::uint32_t> output) const
    {
        const auto image = ReadImage(pack, path);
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

    TextureIndex m_base;
    TextureIndex m_mods;
    SpriteExtensionRegistry m_sprite_ext;
    std::vector<std::shared_ptr<const PackArchive>> m_base_ext_archives;
    std::vector<std::filesystem::path> m_mod_paths;
    std::shared_ptr<platform::media::TextureDecodeCache> m_decode_cache;
    std::filesystem::path m_dump;
    static constexpr std::size_t kCaptureBudget = 256UZ * 1024 * 1024;
    std::size_t m_remaining = kCaptureBudget;
    bool m_vanilla = false;
    bool m_async_decode = false;
    bool m_reported = false;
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
