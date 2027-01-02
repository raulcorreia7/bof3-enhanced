#include "engine/modding/mod_catalog.h"

#include "engine/assets/asset_source.h"
#include "engine/assets/pack_archive.h"
#include "engine/core/fs/fs.h"
#include "engine/core/math/sha256.h"
#include "engine/media/brightmap_rules.h"
#include "engine/media/image_decode.h"
#include "engine/media/textures.h"
#include "engine/modding/script/manifest.h"
#include "engine/platform/os/os.h"
#include "sdk/runtime/mod_ui.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <format>
#include <initializer_list>
#include <iterator>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

#define TOML_EXCEPTIONS 0
#include <toml++/toml.hpp>

namespace modding
{
using namespace runtime;

bool ModPack::HasPayload() const noexcept
{
    return mod || native || movie || media || textures || !theme.empty() || !profile.empty() ||
           !localization.empty() || !localization_tables.empty() || !ui_layout.empty() ||
           !scaling_rules.empty() || !brightmaps.empty() || !mapping.empty() || !ui.Empty();
}

void UiAssets::Overlay(const UiAssets& layer)
{
    if (!layer.fonts.regular.empty())
    {
        fonts.regular = layer.fonts.regular;
    }
    if (!layer.fonts.bold.empty())
    {
        fonts.bold = layer.fonts.bold;
    }
    images.insert(images.end(), layer.images.begin(), layer.images.end());
}

namespace
{
constexpr std::string_view kRenderPrefix = "media/render/";
constexpr std::string_view kBrightmapPrefix = "media/brightmaps/";
constexpr std::string_view kCoveragePrefix = "media/coverage/";
constexpr std::string_view kNormalPrefix = "media/normals/";
constexpr std::string_view kOrmPrefix = "media/orm/";
constexpr std::string_view kEmissionPrefix = "media/emissive/";
constexpr std::string_view kItemPrefix = "media/items/";
constexpr std::string_view kLocalizationAsset = "assets/localization.toml";

std::set<std::filesystem::path> Candidates(const std::filesystem::path& directory,
                                           bool development = false)
{
    std::error_code ec;
    if (!std::filesystem::is_directory(core::os::LinkStatus(directory, ec)))
    {
        return {};
    }

    std::set<std::filesystem::path> paths;
    for (std::filesystem::directory_iterator it(directory, ec), end; it != end; it.increment(ec))
    {
        const auto status = core::os::LinkStatus(it->path(), ec);
        const bool archive = IsPackFilePath(it->path()) && std::filesystem::is_regular_file(status);
        if (!archive && !(development && std::filesystem::is_directory(status)))
        {
            continue;
        }
        paths.insert(it->path());
    }
    return paths;
}

std::vector<std::uint8_t> ReadBytes(const PackArchive& pack, std::string_view path)
{
    const auto size = pack.FileSize(path);
    if (!size || *size == 0 || *size > std::vector<std::uint8_t>{}.max_size())
    {
        return {};
    }
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(*size));
    const auto count = pack.Read(path, 0, std::as_writable_bytes(std::span(bytes)));
    if (!count || *count != bytes.size())
    {
        return {};
    }
    return bytes;
}

std::vector<std::uint8_t> ReadFirstArchiveFont(const PackArchive& pack,
                                               std::initializer_list<std::string_view> paths)
{
    for (const std::string_view path : paths)
    {
        if (pack.FileSize(path).value_or(0) > kMaxLocalizationOutlineFontBytes)
        {
            continue;
        }
        if (auto bytes = ReadBytes(pack, path); !bytes.empty() &&
                                                ActiveModUiOps().validate_outline &&
                                                ActiveModUiOps().validate_outline(bytes))
        {
            return bytes;
        }
    }
    return {};
}

void ReadArchiveOutlineFonts(const PackArchive& pack, ModPack& mod)
{
    if (mod.ui.fonts.regular.empty())
    {
        mod.ui.fonts.regular = ReadFirstArchiveFont(
            pack, {"fonts/ui.ttf", "fonts/ui.otf", "assets/fonts/ui.ttf", "assets/fonts/ui.otf"});
    }
    if (mod.ui.fonts.bold.empty())
    {
        mod.ui.fonts.bold =
            ReadFirstArchiveFont(pack, {"fonts/ui_bold.ttf", "fonts/ui_bold.otf",
                                        "assets/fonts/ui_bold.ttf", "assets/fonts/ui_bold.otf"});
    }
}

void ReadSkinImage(const PackArchive& pack, UiAssets& assets, std::string_view stem, SkinPart part,
                   int width, int height, std::size_t index = 0)
{
    constexpr int max_scale = 4;
    for (const auto extension : {".ktx2", ".png", ".webp"})
    {
        const auto path = std::format("{}{}", stem, extension);
        if (!pack.FileSize(path))
        {
            continue;
        }
        auto image =
            platform::media::DecodeRgba(ReadBytes(pack, path), {.max_width = width * max_scale,
                                                                .max_height = height * max_scale});
        if (!image)
        {
            continue;
        }
        auto patch = std::make_shared<SkinImage>(part, index, image->width, image->height,
                                                 std::move(image->rgba));
        if (patch->Scale({0, 0, 0, width, height}) != 0)
        {
            assets.images.push_back(std::move(patch));
            return;
        }
    }
}

void ReadSkinImages(const PackArchive& pack, UiAssets& assets)
{
    if (std::ranges::none_of(pack.Files(),
                             [](std::string_view path) { return path.starts_with("ui/"); }))
    {
        return;
    }
    ReadSkinImage(pack, assets, "ui/font_page", SkinPart::FontPage, 256, 256);
    ReadSkinImage(pack, assets, "ui/cursor_hand", SkinPart::Cursor, 24, 12);
    for (std::size_t i = 0; i < kSkinIcon8Count; ++i)
    {
        ReadSkinImage(pack, assets, std::format("ui/icons/8x8/{}", i), SkinPart::Icon8, 8, 8, i);
    }
    for (std::size_t i = 0; i < kSkinIcon16Count; ++i)
    {
        ReadSkinImage(pack, assets, std::format("ui/icons/16x16/{}", i), SkinPart::Icon16, 16, 16,
                      i);
    }
    constexpr std::array names{"circle", "cross", "triangle", "square"};
    for (std::size_t i = 0; i < names.size(); ++i)
    {
        ReadSkinImage(pack, assets, std::format("ui/buttons/{}", names[i]), SkinPart::Button, 8, 12,
                      i);
    }
}

std::string ReadText(const PackArchive& pack, std::string_view path,
                     std::size_t limit = std::string{}.max_size())
{
    const auto size = pack.FileSize(path);
    if (!size || *size == 0 || *size > limit)
    {
        return {};
    }
    std::string text(static_cast<std::size_t>(*size), '\0');
    const auto count = pack.Read(path, 0, std::as_writable_bytes(std::span(text)));
    if (!count || *count != text.size() || text.contains('\0'))
    {
        return {};
    }
    return text;
}

std::unique_ptr<const PackArchive> OpenArchive(const std::filesystem::path& path)
{
    std::error_code ec;
    const auto status = core::os::LinkStatus(path, ec);
    if (std::filesystem::is_directory(status) &&
        std::filesystem::is_regular_file(core::os::LinkStatus(path / "mod.toml", ec)))
    {
        return PackArchive::OpenDirectory(path);
    }
    if (!std::filesystem::is_regular_file(status))
    {
        return nullptr;
    }
    return PackArchive::Open(path, runtime::kModArchiveLimits);
}

class PackArchiveHandleCache
{
public:
    std::shared_ptr<const PackArchive> GetOrOpen(const std::filesystem::path& path)
    {
        std::error_code ec;
        const auto st = core::os::LinkStatus(path, ec);
        if (ec || !std::filesystem::is_regular_file(st))
        {
            return nullptr;
        }
        const auto size = std::filesystem::file_size(path, ec);
        if (ec)
        {
            return nullptr;
        }
        const auto mtime = std::filesystem::last_write_time(path, ec);
        if (ec)
        {
            return nullptr;
        }
        const std::string key = path.string();
        {
            const std::scoped_lock lock(m_mutex);
            for (auto it = m_lru.begin(); it != m_lru.end(); ++it)
            {
                if (it->key == key)
                {
                    if (it->size == size && it->mtime == mtime)
                    {
                        m_lru.splice(m_lru.begin(), m_lru, it);
                        return it->archive;
                    }
                    m_lru.erase(it);
                    break;
                }
            }
        }
        auto opened = OpenArchive(path);
        if (!opened)
        {
            return nullptr;
        }
        std::shared_ptr<const PackArchive> shared(std::move(opened));
        {
            const std::scoped_lock lock(m_mutex);
            for (auto it = m_lru.begin(); it != m_lru.end(); ++it)
            {
                if (it->key == key)
                {
                    m_lru.erase(it);
                    break;
                }
            }
            if (m_lru.size() >= kCapacity)
            {
                m_lru.pop_back();
            }
            m_lru.push_front(Entry{
                .key = key,
                .size = size,
                .mtime = mtime,
                .archive = shared,
            });
        }
        return shared;
    }

private:
    static constexpr std::size_t kCapacity = 8U;

    struct Entry
    {
        std::string key;
        std::uintmax_t size = 0U;
        std::filesystem::file_time_type mtime{};
        std::shared_ptr<const PackArchive> archive;
    };

    std::mutex m_mutex;
    std::list<Entry> m_lru;
};

std::shared_ptr<const PackArchive> OpenCachedArchive(const std::filesystem::path& path)
{
    static PackArchiveHandleCache s_cache;
    return s_cache.GetOrOpen(path);
}

} // namespace

bool ValidModID(std::string_view id) noexcept
{
    return !id.empty() && !id.starts_with('-') && !id.ends_with('-') && !id.contains("--") &&
           id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-") == std::string_view::npos;
}

bool ValidModLabel(std::string_view name) noexcept
{
    constexpr auto kDelete = 0x7f;
    return name.find_first_not_of(' ') != std::string_view::npos &&
           std::ranges::none_of(name, [](char c) noexcept
                                { return static_cast<unsigned char>(c) < ' ' || c == kDelete; });
}

namespace
{
// Resolve the optional indexed texture inside this pack's mount. Only the four
// pixel indices can enter the normalized palette, which also fingerprints the asset.
bool ReadTheme(const PackArchive& pack, const modding::PackManifest& manifest, ModPack& mod)
{
    mod.theme = ReadText(pack, "theme.toml");
    if (!manifest.emblem)
    {
        return !mod.theme.empty();
    }
    constexpr std::string_view kAsset = "assets/ui/emblem.txt";
    constexpr std::size_t kPixelCount = 16UZ * 16UZ;
    if (mod.theme.empty() || *manifest.emblem != kAsset)
    {
        return false;
    }
    const auto pixels = ReadText(pack, kAsset, kPixelCount);
    if (pixels.size() != kPixelCount || pixels.find_first_not_of("0123") != std::string::npos)
    {
        return false;
    }
    mod.theme += "\nemblem = \"" + pixels + "\"\n";
    return true;
}

bool ReadPackExtraTables(const PackArchive& pack, std::string_view prefix,
                         std::vector<std::string>& out)
{
    std::vector<std::string> paths;
    for (const auto file : pack.Files())
    {
        if (file.starts_with(prefix) && file.ends_with(".toml"))
        {
            paths.emplace_back(file);
        }
    }
    std::ranges::sort(paths);
    for (const auto& rel : paths)
    {
        const auto text = ReadText(pack, rel);
        if (text.empty())
        {
            return false;
        }
        out.push_back(text);
    }
    return true;
}

bool ReadLanguage(const PackArchive& pack, const modding::PackManifest& manifest, ModPack& mod)
{
    mod.localization = ReadText(pack, kLocalizationAsset);
    if (!ReadPackExtraTables(pack, "assets/localizations/", mod.localization_tables))
    {
        return false;
    }
    if (!manifest.font)
    {
        return !mod.localization.empty() || !mod.localization_tables.empty();
    }
    constexpr std::string_view kFont = "assets/localization.hex";
    if (*manifest.font != kFont)
    {
        return false;
    }
    mod.font_hex = ReadText(pack, kFont);
    return (!mod.localization.empty() || !mod.localization_tables.empty()) && !mod.font_hex.empty();
}

struct TextureKey
{
    std::string_view stem;
    int width;
    int height;
};

std::optional<TextureKey> ParseTextureKey(std::string_view stem) noexcept
{
    constexpr std::string_view kRaw = "tex-";
    constexpr std::size_t kHashLength = 16;
    auto dims = stem;
    if (dims.starts_with(kRaw))
    {
        dims.remove_prefix(kRaw.size());
    }
    const auto dimension = [&dims](char sep)
    {
        constexpr int kPageExtent = 256;
        int n = 0;
        const auto* begin = dims.data();
        const auto* end = begin + dims.size();
        const auto [ptr, ec] = std::from_chars(begin, end, n);
        if (ec != std::errc{} || ptr == end || *ptr != sep || dims.front() == '0' || n < 1 ||
            n > kPageExtent)
        {
            return 0;
        }
        dims.remove_prefix(static_cast<std::size_t>(ptr - begin) + 1U);
        return n;
    };
    const int width = dimension('x');
    const int height = dimension('-');
    if (width == 0 || height == 0 || dims.size() != kHashLength ||
        dims.find_first_not_of("0123456789abcdef") != std::string_view::npos)
    {
        return std::nullopt;
    }
    return TextureKey{stem, width, height};
}

bool PNGFormat(std::span<const std::uint8_t> bytes, std::uint8_t color_type)
{
    constexpr std::size_t kPNGDepthOffset = 24;
    constexpr std::size_t kPNGColorTypeOffset = 25;
    constexpr std::uint8_t kDepth = 8;
    constexpr std::string_view kSignature = "\x89PNG\r\n\x1a\n";
    const std::string_view encoded(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    return bytes.size() > kPNGColorTypeOffset && encoded.starts_with(kSignature) &&
           bytes[kPNGDepthOffset] == kDepth && bytes[kPNGColorTypeOffset] == color_type;
}

bool ItemFileName(std::string_view name) noexcept
{
    constexpr std::array kLastIds{91U, 82U, 67U, 51U, 15U};
    constexpr std::string_view kSuffix = ".png";
    if (!name.ends_with(kSuffix))
    {
        return false;
    }
    name.remove_suffix(kSuffix.size());
    constexpr std::size_t kMinKeyLength = 3;
    if (name.size() < kMinKeyLength || name[0] < '0' || name[0] > '4' || name[1] != '/' ||
        name[2] == '0')
    {
        return false;
    }
    const auto category = static_cast<std::size_t>(name[0] - '0');
    unsigned id = 0;
    const auto parsed = std::from_chars(name.data() + 2, name.data() + name.size(), id);
    return parsed.ec == std::errc{} && parsed.ptr == name.data() + name.size() &&
           id <= kLastIds[category];
}

bool ValidItem(std::string_view name, std::span<const std::uint8_t> bytes)
{
    constexpr std::uint8_t kRgba = 6;
    constexpr int kIconExtent = 32;
    if (!ItemFileName(name) || !PNGFormat(bytes, kRgba))
    {
        return false;
    }
    const auto image =
        platform::media::DecodeRgba(bytes, {.max_width = kIconExtent, .max_height = kIconExtent});
    return image && image->width == kIconExtent && image->height == kIconExtent;
}

bool ValidTextureMap(const PackArchive& pack, std::string_view prefix, std::string_view name,
                     std::span<const std::uint8_t> bytes)
{
    const bool render = prefix == kRenderPrefix;
    if (!name.ends_with(".png") && !(render && name.ends_with(".rgba")))
    {
        return false;
    }
    const auto suffix =
        render || prefix == kEmissionPrefix ? EmissionSuffix(name) : std::string_view{};
    const auto key = ParseTextureKey(name.substr(0, name.rfind('.') - suffix.size()));
    if (!key)
    {
        return false;
    }
    if (render && suffix.empty())
    {
        return true;
    }

    // Coverage and legacy masks belong to the exact albedo in this archive.
    const bool paired = prefix == kBrightmapPrefix || prefix == kCoveragePrefix;
    if (paired)
    {
        const auto albedo = std::format("{}{}", kRenderPrefix, key->stem);
        if (!pack.FileSize(albedo + ".png") && !pack.FileSize(albedo + ".rgba"))
        {
            return false;
        }
    }
    constexpr std::uint8_t kRgb = 2;
    constexpr std::uint8_t kRgba = 6;
    const bool allow_gray = paired || render || prefix == kEmissionPrefix;
    const bool gray = allow_gray && PNGFormat(bytes, 0);
    const bool color = !paired && (PNGFormat(bytes, kRgb) || PNGFormat(bytes, kRgba));
    if (!gray && !color)
    {
        return false;
    }
    constexpr int kRenderScale = 4;
    const int scale = prefix == kBrightmapPrefix ? 1 : kRenderScale;
    const auto image = platform::media::DecodeRgba(
        bytes, {.max_width = key->width * scale, .max_height = key->height * scale});
    return image && ((image->width == key->width * scale && image->height == key->height * scale) ||
                     (!paired && image->width == key->width && image->height == key->height));
}

bool HashRenderDocument(const PackArchive& pack, std::string_view path, core::hash::Sha256& hasher)
{
    const auto text = ReadText(pack, path);
    if (text.empty())
    {
        return false;
    }
    const auto config = toml::parse(text);
    if (!config)
    {
        return false;
    }
    const auto& root = config.table();
    if ((path != kRenderSettingsPath || root.contains("schema")) &&
        root["schema"].value_exact<std::int64_t>() != kBaseSchemaVersion)
    {
        return false;
    }
    hasher.Update(path);
    hasher.Update(text);
    return true;
}

bool HashTextureFile(const PackArchive& pack, std::string_view path, std::string_view prefix,
                     core::hash::Sha256& hasher)
{
    if (path == kRenderSettingsPath)
    {
        return HashRenderDocument(pack, path, hasher);
    }
    const auto name = path.substr(prefix.size());
    const auto bytes = pack.ReadAll(path);
    if (!bytes || bytes->empty())
    {
        return false;
    }
    const auto* raw = reinterpret_cast<const std::uint8_t*>(bytes->data());
    const std::span<const std::uint8_t> payload(raw, bytes->size());
    if (prefix == kItemPrefix ? !ValidItem(name, payload)
                              : !ValidTextureMap(pack, prefix, name, payload))
    {
        return false;
    }
    hasher.Update(path);
    hasher.Update(payload);
    return true;
}

std::string_view TexturePrefix(std::string_view path)
{
    if (!path.starts_with("media/"))
    {
        return {};
    }
    if (path == kRenderSettingsPath)
    {
        return kRenderSettingsPath;
    }
    for (const auto prefix : {kRenderPrefix, kBrightmapPrefix, kCoveragePrefix, kItemPrefix,
                              kNormalPrefix, kOrmPrefix, kEmissionPrefix})
    {
        if (path.starts_with(prefix))
        {
            return prefix;
        }
    }
    return {};
}

bool RequiresTextureFlag(std::string_view path)
{
    const auto prefix = TexturePrefix(path);
    return !prefix.empty() && (prefix != kRenderPrefix || IsCompanionBrightmapFilename(path));
}

bool IsSessionMedia(std::string_view path)
{
    constexpr std::array roots{"media/xa/", "media/movies/", "emi/"};
    return std::ranges::any_of(roots, [path](auto root) { return path.starts_with(root); });
}

bool HashPresentationImages(const PackArchive& pack, std::span<const std::string_view> files,
                            ModPack& mod)
{
    core::hash::Sha256 hasher;
    hasher.Update(mod.texture_digest);
    constexpr std::size_t kChunkBytes = 32UZ * 1024;
    std::array<std::byte, kChunkBytes> buffer;
    bool any = false;
    for (const auto path : files)
    {
        if (!IsPresentationImage(ClassifyPresentationAsset(path)))
        {
            continue;
        }
        const auto size = pack.FileSize(path).value_or(0);
        if (size == 0)
        {
            return false;
        }
        hasher.Update(path);
        hasher.Update(std::format(":{}:", size));
        for (std::uint64_t offset = 0; offset < size;)
        {
            const auto count = std::min<std::uint64_t>(size - offset, buffer.size());
            const auto chunk = std::span(buffer).first(static_cast<std::size_t>(count));
            if (pack.Read(path, offset, chunk) != count)
            {
                return false;
            }
            hasher.Update(chunk);
            offset += count;
        }
        any = true;
    }
    if (!any)
    {
        return false;
    }
    auto digest = hasher.FinalizeHex();
    if (digest.empty())
    {
        return false;
    }
    mod.texture_digest = std::move(digest);
    mod.image_digest_pending = false;
    return true;
}

bool ReadPresentationFile(const PackArchive& pack, std::string_view path, PresentationAsset kind,
                          core::hash::Sha256& hasher, ModPack& mod)
{
    if (kind != PresentationAsset::None)
    {
        mod.textures = true;
        if (IsPresentationImage(kind))
        {
            mod.image_digest_pending = true;
            return pack.FileSize(path).value_or(0) != 0;
        }
        return HashRenderDocument(pack, path, hasher);
    }
    if (path.starts_with(kSpriteExtensionsPrefix))
    {
        const auto payload = pack.ReadAll(path);
        if (!payload)
        {
            return false;
        }
        hasher.Update(path);
        hasher.Update(*payload);
        mod.textures |= path.ends_with("/extensions.json");
        return true;
    }
    const auto prefix = TexturePrefix(path);
    if (prefix.empty())
    {
        return true;
    }
    mod.textures = true;
    return HashTextureFile(pack, path, prefix, hasher);
}

bool ReadPresentationFiles(const PackArchive& pack, const PackManifest& manifest, ModPack& mod,
                           bool eager)
{
    const auto files = pack.Files();
    std::optional<core::hash::Sha256> hasher;
    bool undeclared_render = false;
    for (const auto path : files)
    {
        mod.session_media = mod.session_media || IsSessionMedia(path);
        const auto kind = ClassifyPresentationAsset(path);
        if (kind == PresentationAsset::None && !manifest.textures)
        {
            if (RequiresTextureFlag(path))
            {
                return false;
            }
            undeclared_render |=
                path.starts_with(kRenderPrefix) || path.starts_with(kSpriteExtensionsPrefix);
            continue;
        }
        if (!hasher)
        {
            hasher.emplace();
        }
        if (!ReadPresentationFile(pack, path, kind, *hasher, mod))
        {
            return false;
        }
    }
    if (!mod.textures)
    {
        return !manifest.textures;
    }
    // Implicit assets must not mount legacy files that skipped validation and fingerprinting.
    if (undeclared_render)
    {
        return false;
    }
    mod.texture_digest = hasher->FinalizeHex();
    return !mod.texture_digest.empty() &&
           (!mod.image_digest_pending || !eager || HashPresentationImages(pack, files, mod));
}

template <typename ReadRuleFn> bool LoadBrightmapRules(ModPack& mod, ReadRuleFn&& read_rule)
{
    const auto refs = ExtractBrightmapRuleFiles(mod.brightmaps);
    if (!refs)
    {
        return false;
    }
    for (const auto& ref : *refs)
    {
        if (!IsSafeAssetPath(ref.file))
        {
            return false;
        }
        std::string rule_text = read_rule(ref.file);
        if (rule_text.empty())
        {
            return false;
        }
        mod.brightmap_rules.emplace(ref.file, std::move(rule_text));
    }
    return true;
}

bool ReadOptionalArchiveDoc(const PackArchive& pack, const std::optional<std::string>& path,
                            std::string& out)
{
    if (!path)
    {
        return true;
    }
    out = ReadText(pack, *path);
    return !out.empty();
}

std::string UiDigest(const UiAssets& assets)
{
    if (assets.Empty())
    {
        return {};
    }
    core::hash::Sha256 digest;
    digest.Update(std::format("{}:{}", assets.fonts.regular.size(), assets.fonts.bold.size()));
    digest.Update(assets.fonts.regular);
    digest.Update(assets.fonts.bold);
    for (const auto& image : assets.images)
    {
        digest.Update(std::format("{}:{}:{}x{}:", static_cast<int>(image->part), image->index,
                                  image->width, image->height));
        digest.Update(image->rgba);
    }
    return digest.FinalizeHex();
}

bool ReadAuxiliaryAssets(const PackArchive& pack, const modding::PackManifest& manifest,
                         ModPack& mod)
{
    if (!ReadOptionalArchiveDoc(pack, manifest.ui_layout, mod.ui_layout) ||
        !ReadOptionalArchiveDoc(pack, manifest.scaling_rules, mod.scaling_rules) ||
        !ReadOptionalArchiveDoc(pack, manifest.brightmaps, mod.brightmaps) ||
        !ReadOptionalArchiveDoc(pack, manifest.mapping, mod.mapping))
    {
        return false;
    }
    if (manifest.brightmaps &&
        !LoadBrightmapRules(mod, [&](std::string_view file) { return ReadText(pack, file); }))
    {
        return false;
    }
    ReadArchiveOutlineFonts(pack, mod);
    ReadSkinImages(pack, mod.ui);
    mod.ui.digest = UiDigest(mod.ui);
    return true;
}

bool AddSource(ModPack& mod, std::string_view name, std::string source)
{
    if (source.empty() || source.contains('\0') || name.contains("..") ||
        name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-/.") !=
            std::string_view::npos)
    {
        return false;
    }
    return mod.scripts.emplace(name, std::move(source)).second;
}

bool HasEntry(const ModPack& mod)
{
    return mod.scripts.contains("control.luau") || mod.scripts.contains("mod.luau") ||
           mod.scripts.contains("data.luau") || mod.scripts.contains("data-updates.luau") ||
           mod.scripts.contains("data-final-fixes.luau");
}

bool ReadScripts(const PackArchive& pack, ModPack& mod)
{
    constexpr std::string_view kScriptsPrefix = "scripts/";
    for (const auto path : pack.Files())
    {
        if (path.starts_with(kScriptsPrefix) && path.ends_with(".luau") &&
            !AddSource(mod, path.substr(kScriptsPrefix.size()), ReadText(pack, path)))
        {
            return false;
        }
    }
    return HasEntry(mod);
}

bool ReadThemeEntry(const PackArchive& pack, bool flagged, ModPack& mod)
{
    mod.theme = ReadText(pack, "assets/themes/" + mod.id + ".toml");
    if (mod.theme.empty())
    {
        return false;
    }
    if (!flagged)
    {
        return true;
    }
    constexpr std::size_t kPixelCount = 16UZ * 16UZ;
    auto pixels = ReadText(pack, "assets/themes/" + mod.id + ".txt", kPixelCount + 1U);
    if (pixels.ends_with('\n'))
    {
        pixels.pop_back();
    }
    if (pixels.size() != kPixelCount || pixels.find_first_not_of("0123") != std::string::npos)
    {
        return false;
    }
    mod.theme += "\nemblem = \"" + pixels + "\"\n";
    return true;
}

bool ReadLanguageEntry(const PackArchive& pack, bool flagged, ModPack& mod)
{
    constexpr std::string_view kLocalePrefix = "locale-";
    if (!mod.id.starts_with(kLocalePrefix) || mod.id.size() == kLocalePrefix.size())
    {
        return false;
    }
    const std::string code = mod.id.substr(kLocalePrefix.size());
    mod.localization = ReadText(pack, "assets/localizations/" + code + ".toml");
    if (!ReadPackExtraTables(pack, "assets/localizations/" + code + "/", mod.localization_tables))
    {
        return false;
    }
    if (mod.localization.empty() && mod.localization_tables.empty())
    {
        return false;
    }
    ReadArchiveOutlineFonts(pack, mod);
    if (!flagged)
    {
        return true;
    }
    mod.font_hex = ReadText(pack, "assets/localizations/" + code + ".hex");
    return !mod.font_hex.empty();
}

std::optional<ModPack> ReadBundleEntry(const PackArchive& pack, const modding::BundleEntry& entry,
                                       modding::BundleKind kind,
                                       const std::filesystem::path& filename)
{
    ModPack mod;
    mod.filename = filename;
    mod.id = entry.id;
    mod.name = entry.name;
    if (!ValidModID(mod.id) || !ValidModLabel(mod.name))
    {
        return std::nullopt;
    }
    const bool valid = kind == modding::BundleKind::Themes
                           ? ReadThemeEntry(pack, entry.flagged, mod)
                           : ReadLanguageEntry(pack, entry.flagged, mod);
    return valid ? std::optional<ModPack>{std::move(mod)} : std::nullopt;
}

bool ValidBundleHeader(const modding::BundleManifest& bundle)
{
    return ValidModID(bundle.id) && ValidModLabel(bundle.name) &&
           (!bundle.description || ValidModLabel(*bundle.description));
}

// Duplicate IDs are collected here and erased by the caller, so a filename
// cannot decide which pack wins.
void AppendPack(std::vector<ModPack>& mods, std::set<std::string>& ids,
                std::set<std::string>& duplicates, ModPack mod)
{
    if (!ids.insert(mod.id).second)
    {
        duplicates.insert(mod.id);
    }
    mods.push_back(std::move(mod));
}

bool ReadIdentity(const modding::PackManifest& manifest, ModPack& mod)
{
    mod.id = manifest.id;
    mod.name = manifest.name;
    mod.description = manifest.description.value_or(std::string{});
    mod.version = manifest.version.value_or(std::string{});
    mod.category = manifest.category.value_or(std::string{});
    mod.min_engine_version = manifest.min_engine_version.value_or(std::string{});
    mod.default_enabled = manifest.default_enabled;
    mod.movie = manifest.movie;
    mod.media = manifest.media;
    return (!manifest.description || ValidModLabel(mod.description)) && ValidModID(mod.id) &&
           ValidModLabel(mod.name);
}

bool ReadOptionalArchiveText(const PackArchive& pack, const std::string& field,
                             std::string_view asset_name, std::string& out)
{
    if (field != asset_name)
    {
        return field.empty();
    }
    out = ReadText(pack, asset_name);
    return !out.empty();
}

bool ReadHybridAssets(const PackArchive& pack, const modding::PackManifest& manifest, ModPack& mod)
{
    if (manifest.movie || manifest.media)
    {
        mod.movie = manifest.movie;
        mod.media = manifest.media;
        mod.session_media = mod.session_media || manifest.movie || manifest.media;
    }
    const bool theme_ok =
        !manifest.theme || (*manifest.theme == "theme.toml" && ReadTheme(pack, manifest, mod));
    const bool profile_ok =
        ReadOptionalArchiveText(pack, manifest.profile.value_or(""), "profile.toml", mod.profile);
    const bool lang_ok = !manifest.localization || (*manifest.localization == kLocalizationAsset &&
                                                    ReadLanguage(pack, manifest, mod));
    return theme_ok && profile_ok && lang_ok && ReadAuxiliaryAssets(pack, manifest, mod);
}

std::vector<ModPack> ReadSelectableMod(const PackArchive& pack, modding::PackManifest& manifest,
                                       std::string text, const std::filesystem::path& path,
                                       bool direct)
{
    ModPack mod;
    mod.filename = path.filename();
    mod.source_path = path;
    mod.from_archive = !pack.IsDirectory();
    // Installation and executable consent both compare complete fingerprints before activation.
    const bool eager = direct || manifest.script || manifest.native;
    if (!ReadIdentity(manifest, mod) || !ReadPresentationFiles(pack, manifest, mod, eager))
    {
        return {};
    }
    mod.native = std::move(manifest.native);
    mod.order = std::move(manifest.order);
    mod.mod = std::move(manifest.script);
    mod.manifest_text = std::move(text);
    if ((mod.mod && !ReadScripts(pack, mod)) || !ReadHybridAssets(pack, manifest, mod) ||
        (!mod.HasPayload() && mod.order.dependencies.empty()))
    {
        return {};
    }
    std::vector<ModPack> result;
    result.push_back(std::move(mod));
    return result;
}

std::vector<ModPack> ReadBundle(const PackArchive& pack, const modding::BundleManifest& bundle,
                                const std::filesystem::path& filename)
{
    if (!ValidBundleHeader(bundle) || bundle.entries.empty())
    {
        return {};
    }
    std::vector<ModPack> mods;
    std::set<std::string> ids;
    std::set<std::string> duplicates;
    for (const auto& entry : bundle.entries)
    {
        auto mod = ReadBundleEntry(pack, entry, bundle.kind, filename);
        if (!mod)
        {
            return {};
        }
        AppendPack(mods, ids, duplicates, std::move(*mod));
    }
    std::erase_if(mods, [&](const ModPack& mod) { return duplicates.contains(mod.id); });
    return mods;
}

enum class CatalogFile : std::uint8_t
{
    Single,
    Bundle,
    Any,
};

std::vector<ModPack> ReadCatalogFile(const std::filesystem::path& path, CatalogFile accept)
{
    const auto pack = OpenArchive(path);
    if (!pack)
    {
        return {};
    }
    auto text = ReadText(*pack, "mod.toml");
    auto manifest = modding::ParseCatalogManifest(text);
    if (!manifest)
    {
        return {};
    }
    auto* single = std::get_if<modding::PackManifest>(&*manifest);
    if (single)
    {
        if (accept == CatalogFile::Bundle)
        {
            return {};
        }
        return ReadSelectableMod(*pack, *single, std::move(text), path,
                                 accept == CatalogFile::Single);
    }
    if (accept == CatalogFile::Single || (accept == CatalogFile::Any && pack->IsDirectory()) ||
        std::ranges::any_of(pack->Files(), RequiresTextureFlag))
    {
        return {};
    }
    return ReadBundle(*pack, std::get<modding::BundleManifest>(*manifest), path.filename());
}

std::vector<std::string> ListArchivePackAssets(const std::filesystem::path& archive_path,
                                               std::string_view prefix)
{
    std::vector<std::string> out;
    const auto archive = OpenCachedArchive(archive_path);
    if (!archive)
    {
        return out;
    }
    for (const auto& file : archive->Files())
    {
        if (!IsSafeAssetPath(file) || (!prefix.empty() && !file.starts_with(prefix)))
        {
            continue;
        }
        out.emplace_back(file);
    }
    return out;
}

std::vector<std::string> ListLoosePackAssets(const std::filesystem::path& root,
                                             std::string_view prefix)
{
    std::vector<std::string> out;
    std::error_code ec;
    if (!std::filesystem::is_directory(core::os::LinkStatus(root, ec)))
    {
        return out;
    }
    for (std::filesystem::recursive_directory_iterator it(root, ec), end; !ec && it != end;
         it.increment(ec))
    {
        const auto st = core::os::LinkStatus(it->path(), ec);
        if (std::filesystem::is_symlink(st) || !std::filesystem::is_regular_file(st))
        {
            continue;
        }
        const std::string rel = it->path().lexically_relative(root).generic_string();
        if (!IsSafeAssetPath(rel) || (!prefix.empty() && !rel.starts_with(prefix)))
        {
            continue;
        }
        out.push_back(rel);
    }
    std::ranges::sort(out);
    return out;
}

} // namespace

bool ModPack::FinalizeTextureDigest()
{
    if (!image_digest_pending)
    {
        return true;
    }
    const auto pack = OpenArchive(source_path);
    return pack && HashPresentationImages(*pack, pack->Files(), *this);
}

bool IsSafeAssetPath(std::string_view rel_path) noexcept
{
    return core::fs::IsSafeRelativePath(rel_path);
}

std::optional<std::uint64_t> PackAssetSize(const ModPack& pack, std::string_view path)
{
    if (pack.source_path.empty() || !IsSafeAssetPath(path))
    {
        return std::nullopt;
    }
    if (pack.from_archive)
    {
        const auto archive = OpenCachedArchive(pack.source_path);
        return archive ? archive->FileSize(path) : std::nullopt;
    }
    const auto target = AssetSource::ResolveLooseFile(pack.source_path, path);
    if (!target)
    {
        return std::nullopt;
    }
    std::error_code ec;
    const auto size = std::filesystem::file_size(*target, ec);
    return ec ? std::nullopt : std::optional(size);
}

std::optional<std::size_t> ReadPackAssetAt(const ModPack& pack, std::string_view path,
                                           std::uint64_t offset, std::span<std::byte> out)
{
    if (pack.source_path.empty() || !IsSafeAssetPath(path))
    {
        return std::nullopt;
    }
    if (pack.from_archive)
    {
        const auto archive = OpenCachedArchive(pack.source_path);
        return archive ? archive->Read(path, offset, out) : std::nullopt;
    }
    const auto target = AssetSource::ResolveLooseFile(pack.source_path, path);
    if (!target || !std::in_range<std::int64_t>(offset))
    {
        return std::nullopt;
    }
    auto input = core::fs::OpenFile(*target, "rb");
    if (!input || !core::fs::SeekFile(input.get(), static_cast<std::int64_t>(offset)))
    {
        return std::nullopt;
    }
    const auto got = out.empty() ? 0UZ : std::fread(out.data(), 1, out.size(), input.get());
    return std::ferror(input.get()) ? std::nullopt : std::optional(got);
}

std::optional<std::string> ReadPackAsset(const ModPack& pack, std::string_view rel_path,
                                         std::size_t max_bytes)
{
    const auto size = PackAssetSize(pack, rel_path);
    if (!size || *size > std::min(max_bytes, std::string{}.max_size()))
    {
        return std::nullopt;
    }
    std::string data(static_cast<std::size_t>(*size), '\0');
    if (ReadPackAssetAt(pack, rel_path, 0, std::as_writable_bytes(std::span(data))) != data.size())
    {
        return std::nullopt;
    }
    return data;
}

std::vector<std::string> ListPackAssets(const ModPack& pack, std::string_view prefix)
{
    if (pack.source_path.empty())
    {
        return {};
    }
    return pack.from_archive ? ListArchivePackAssets(pack.source_path, prefix)
                             : ListLoosePackAssets(pack.source_path, prefix);
}

std::optional<ModPack> ReadModFile(const std::filesystem::path& path)
{
    auto mods = ReadCatalogFile(path, CatalogFile::Single);
    return mods.empty() ? std::nullopt : std::optional{std::move(mods.front())};
}

std::vector<ModPack> ReadBundleFile(const std::filesystem::path& path)
{
    return ReadCatalogFile(path, CatalogFile::Bundle);
}

bool CanAddMod(const std::filesystem::path& directory, std::string_view id)
{
    const auto paths = Candidates(directory);
    return std::ranges::none_of(paths,
                                [&](const auto& file)
                                {
                                    const auto pack = ReadModFile(file);
                                    return pack && pack->id == id;
                                });
}

bool IsLegacyPackPath(const std::filesystem::path& path)
{
    const std::string ext = path.extension().string();
    return IsPackExtension(ext) && !IsPrimaryPackExtension(ext);
}

std::vector<ModPack> DiscoverMods(const std::filesystem::path& directory, bool development)
{
    std::vector<ModPack> mods;
    std::set<std::string> primary_ids;
    std::set<std::string> primary_duplicates;
    std::set<std::string> legacy_ids;
    std::set<std::string> legacy_duplicates;
    const auto candidates = Candidates(directory, development);

    // Primary pass: .zip packs and development directories.
    for (const auto& path : candidates)
    {
        std::error_code ec;
        if (IsLegacyPackPath(path) &&
            !(development && std::filesystem::is_directory(core::os::LinkStatus(path, ec))))
        {
            continue;
        }
        for (auto& mod : ReadCatalogFile(path, CatalogFile::Any))
        {
            AppendPack(mods, primary_ids, primary_duplicates, std::move(mod));
        }
    }

    // Legacy pass: .pk4 packs, skipped when a .zip (or dev directory) owns the same ID.
    for (const auto& path : candidates)
    {
        std::error_code ec;
        if ((development && std::filesystem::is_directory(core::os::LinkStatus(path, ec))) ||
            !IsLegacyPackPath(path))
        {
            continue;
        }
        for (auto& mod : ReadCatalogFile(path, CatalogFile::Any))
        {
            if (primary_ids.contains(mod.id))
            {
                continue;
            }
            AppendPack(mods, legacy_ids, legacy_duplicates, std::move(mod));
        }
    }

    std::erase_if(
        mods, [&](const ModPack& mod)
        { return primary_duplicates.contains(mod.id) || legacy_duplicates.contains(mod.id); });
    std::ranges::stable_sort(mods, {}, &ModPack::filename);
    return mods;
}
} // namespace modding
