#include "engine/modding/mod_catalog.h"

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

namespace
{
constexpr std::size_t kManifestLimit = 64UZ * 1024;
constexpr std::size_t kDocumentLimit = 64UZ * 1024;
constexpr std::size_t kNameLimit = 128;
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

    // Keep the lexicographically first filenames within the catalog limit.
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
        if (paths.size() > kMaxCatalogPacks)
        {
            paths.erase(std::prev(paths.end()));
        }
    }
    return paths;
}

std::vector<std::uint8_t> ReadBytes(const PackArchive& pack, std::string_view path,
                                    std::size_t limit)
{
    const auto size = pack.FileSize(path);
    if (!size || *size == 0 || *size > limit)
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
        if (auto bytes = ReadBytes(pack, path, runtime::kMaxLocalizationOutlineFontBytes);
            !bytes.empty())
        {
            return bytes;
        }
    }
    return {};
}

void ReadArchiveOutlineFonts(const PackArchive& pack, ModPack& mod)
{
    if (mod.font_ui_ttf.empty())
    {
        mod.font_ui_ttf = ReadFirstArchiveFont(
            pack, {"fonts/ui.ttf", "fonts/ui.otf", "assets/fonts/ui.ttf", "assets/fonts/ui.otf"});
    }
    if (mod.font_ui_bold_ttf.empty())
    {
        mod.font_ui_bold_ttf =
            ReadFirstArchiveFont(pack, {"fonts/ui_bold.ttf", "fonts/ui_bold.otf",
                                        "assets/fonts/ui_bold.ttf", "assets/fonts/ui_bold.otf"});
    }
}

std::string ReadText(const PackArchive& pack, std::string_view path, std::size_t limit)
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
    if (!std::filesystem::is_regular_file(core::os::LinkStatus(path, ec)) ||
        std::filesystem::file_size(path, ec) > kArchiveLimit)
    {
        return nullptr;
    }
    constexpr PackLimits kLimits{.max_entries = 8192, .max_total_size = kArchiveLimit};
    return PackArchive::Open(path, kLimits);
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
        if (ec || size > kArchiveLimit)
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
        constexpr PackLimits kLimits{.max_entries = 8192, .max_total_size = kArchiveLimit};
        auto opened = PackArchive::Open(path, kLimits);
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
    return !id.empty() && id.size() <= kNameLimit && !id.starts_with('-') && !id.ends_with('-') &&
           !id.contains("--") &&
           id.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-") == std::string_view::npos;
}

bool ValidModLabel(std::string_view name) noexcept
{
    constexpr auto kDelete = 0x7f;
    return name.size() <= kNameLimit && name.find_first_not_of(' ') != std::string_view::npos &&
           std::ranges::none_of(name, [](char c) noexcept
                                { return static_cast<unsigned char>(c) < ' ' || c == kDelete; });
}

namespace
{
// Resolve the optional indexed texture inside this pack's mount. Only the four
// pixel indices can enter the normalized palette, which also fingerprints the asset.
bool ReadTheme(const PackArchive& pack, const modding::PackManifest& manifest, ModPack& mod)
{
    mod.theme = ReadText(pack, "theme.toml", kDocumentLimit);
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
    std::size_t remaining = runtime::kMaxLocalizationTotalTableBytes;
    for (const auto& rel : paths)
    {
        const auto text =
            ReadText(pack, rel, std::min(remaining, runtime::kMaxLocalizationCatalogBytes));
        if (text.empty())
        {
            return false;
        }
        remaining -= text.size();
        out.push_back(text);
    }
    return true;
}

bool ReadLanguage(const PackArchive& pack, const modding::PackManifest& manifest, ModPack& mod)
{
    mod.localization = ReadText(pack, kLocalizationAsset, runtime::kMaxLocalizationCatalogBytes);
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
    mod.font_hex = ReadText(pack, kFont, runtime::kMaxLocalizationFontBytes);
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
        const auto* end = dims.data() + dims.size();
        const auto [ptr, ec] = std::from_chars(dims.data(), end, n);
        if (ec != std::errc{} || ptr == end || *ptr != sep || dims.front() == '0' || n < 1 ||
            n > kPageExtent)
        {
            return 0;
        }
        dims.remove_prefix(static_cast<std::size_t>(ptr - dims.data()) + 1U);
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

bool HashTextureFile(const PackArchive& pack, std::string_view path, std::string_view prefix,
                     core::hash::Sha256& hasher)
{
    if (path == kRenderSettingsPath)
    {
        const auto text = ReadText(pack, path, kMaxRenderTOMLBytes);
        if (text.empty())
        {
            return false;
        }
        const auto config = toml::parse(text);
        if (!config || (config.table().contains("schema") &&
                        config.table()["schema"].value_exact<std::int64_t>() != kBaseSchemaVersion))
        {
            return false;
        }
        hasher.Update(path);
        hasher.Update(text);
        return true;
    }
    constexpr std::size_t kMaxEncodedPNGBytes = 16UZ * 1024UZ * 1024UZ;
    const auto name = path.substr(prefix.size());
    const auto bytes = pack.ReadAll(path, prefix == kRenderPrefix && name.ends_with(".rgba")
                                              ? kArchiveLimit
                                              : kMaxEncodedPNGBytes);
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

bool ReadTextures(const PackArchive& pack, ModPack& mod)
{
    core::hash::Sha256 hasher;
    bool any = false;
    for (const auto path : pack.Files())
    {
        const auto prefix = TexturePrefix(path);
        if (prefix.empty())
        {
            continue;
        }
        if (!HashTextureFile(pack, path, prefix, hasher))
        {
            return false;
        }
        any = true;
    }
    if (!any)
    {
        return false;
    }
    mod.texture_digest = hasher.FinalizeHex();
    return !mod.texture_digest.empty();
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
    out = ReadText(pack, *path, kDocumentLimit);
    return !out.empty();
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
        !LoadBrightmapRules(mod, [&](std::string_view file)
                            { return ReadText(pack, file, kDocumentLimit); }))
    {
        return false;
    }
    ReadArchiveOutlineFonts(pack, mod);
    return true;
}

bool HasAuxiliaryPayload(const ModPack& mod) noexcept
{
    return !mod.ui_layout.empty() || !mod.scaling_rules.empty() || !mod.brightmaps.empty() ||
           !mod.mapping.empty() || !mod.font_ui_ttf.empty() || !mod.font_ui_bold_ttf.empty() ||
           mod.session_media;
}

bool ReadPayload(const PackArchive& pack, const modding::PackManifest& manifest, ModPack& mod)
{
    if (!ReadAuxiliaryAssets(pack, manifest, mod))
    {
        return false;
    }
    if (manifest.movie || manifest.media)
    {
        mod.movie = manifest.movie;
        mod.media = manifest.media;
        mod.session_media = true;
    }
    if (manifest.textures)
    {
        mod.textures = true;
        if (!ReadTextures(pack, mod))
        {
            return false;
        }
        if (manifest.profile)
        {
            mod.profile = ReadText(pack, "profile.toml", kDocumentLimit);
            return !mod.profile.empty();
        }
        return true;
    }
    if (manifest.theme == "theme.toml")
    {
        return ReadTheme(pack, manifest, mod);
    }
    if (manifest.profile == "profile.toml")
    {
        mod.profile = ReadText(pack, "profile.toml", kDocumentLimit);
        return !mod.profile.empty();
    }
    if (manifest.localization == kLocalizationAsset)
    {
        return ReadLanguage(pack, manifest, mod);
    }
    return HasAuxiliaryPayload(mod);
}

constexpr std::size_t kMaxScripts = 128;
constexpr std::size_t kMaxSource = 256UZ * 1024;
constexpr std::size_t kMaxPackSource = 2UZ * 1024 * 1024;

bool AddSource(ModPack& mod, std::string_view name, std::string source, std::size_t& total)
{
    total += source.size();
    if (source.empty() || source.contains('\0') || total > kMaxPackSource ||
        mod.scripts.size() >= kMaxScripts || name.size() > kNameLimit || name.contains("..") ||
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
    std::size_t total = 0;
    constexpr std::string_view kScriptsPrefix = "scripts/";
    for (const auto path : pack.Files())
    {
        if (path.starts_with(kScriptsPrefix) && path.ends_with(".luau") &&
            !AddSource(mod, path.substr(kScriptsPrefix.size()), ReadText(pack, path, kMaxSource),
                       total))
        {
            return false;
        }
    }
    return HasEntry(mod);
}

bool ReadThemeEntry(const PackArchive& pack, bool flagged, ModPack& mod)
{
    mod.theme = ReadText(pack, "assets/themes/" + mod.id + ".toml", kDocumentLimit);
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
    mod.localization = ReadText(pack, "assets/localizations/" + code + ".toml",
                                runtime::kMaxLocalizationCatalogBytes);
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
    mod.font_hex =
        ReadText(pack, "assets/localizations/" + code + ".hex", runtime::kMaxLocalizationFontBytes);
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

std::vector<std::uint8_t> ReadLooseBytes(const std::filesystem::path& path, std::size_t limit)
{
    std::error_code ec;
    if (!std::filesystem::is_regular_file(core::os::LinkStatus(path, ec)))
    {
        return {};
    }
    const auto size = std::filesystem::file_size(path, ec);
    if (ec || size == 0U || size > limit)
    {
        return {};
    }
    auto input = core::fs::OpenFile(path, "rb");
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    if (!input || std::fread(bytes.data(), 1, bytes.size(), input.get()) != bytes.size())
    {
        return {};
    }
    return bytes;
}

std::vector<std::uint8_t> ReadFirstLooseFont(const std::filesystem::path& root,
                                             std::initializer_list<std::string_view> paths)
{
    for (const std::string_view rel : paths)
    {
        if (auto bytes = ReadLooseBytes(root / rel, runtime::kMaxLocalizationOutlineFontBytes);
            !bytes.empty())
        {
            return bytes;
        }
    }
    return {};
}

std::string ReadLoose(const std::filesystem::path& path, std::size_t limit)
{
    std::error_code ec;
    if (!std::filesystem::is_regular_file(core::os::LinkStatus(path, ec)))
    {
        return {};
    }
    const auto size = std::filesystem::file_size(path, ec);
    if (ec || size > limit)
    {
        return {};
    }
    auto input = core::fs::OpenFile(path, "rb");
    std::string bytes(static_cast<std::size_t>(size), '\0');
    if (!input || std::fread(bytes.data(), 1, bytes.size(), input.get()) != bytes.size())
    {
        return {};
    }
    return bytes;
}

bool ReadLooseScripts(const std::filesystem::path& dir, ModPack& mod)
{
    std::error_code ec;
    if (!std::filesystem::is_directory(core::os::LinkStatus(dir, ec)))
    {
        return false;
    }
    std::size_t total = 0;
    std::size_t entries = 0;
    constexpr std::size_t kEntryLimit = 1024;
    for (std::filesystem::recursive_directory_iterator it(dir, ec), end; !ec && it != end;
         it.increment(ec))
    {
        if (++entries > kEntryLimit ||
            std::filesystem::is_symlink(core::os::LinkStatus(it->path(), ec)))
        {
            return false;
        }
        const auto& path = it->path();
        if (path.extension() == ".luau" &&
            !AddSource(mod, path.lexically_relative(dir).generic_string(),
                       ReadLoose(path, kMaxSource), total))
        {
            return false;
        }
    }
    return !ec && HasEntry(mod);
}

bool ReadOptionalArchiveText(const PackArchive& pack, const std::string& field,
                             std::string_view asset_name, std::string& out)
{
    if (field != asset_name)
    {
        return true;
    }
    out = ReadText(pack, asset_name, kDocumentLimit);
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
    if (manifest.textures)
    {
        mod.textures = true;
        if (!ReadTextures(pack, mod))
        {
            return false;
        }
    }
    const bool theme_ok = manifest.theme != "theme.toml" || ReadTheme(pack, manifest, mod);
    const bool profile_ok =
        ReadOptionalArchiveText(pack, manifest.profile.value_or(""), "profile.toml", mod.profile);
    const bool lang_ok =
        manifest.localization != kLocalizationAsset || ReadLanguage(pack, manifest, mod);
    return theme_ok && profile_ok && lang_ok && ReadAuxiliaryAssets(pack, manifest, mod);
}

bool ReadLooseAsset(const std::filesystem::path& path, const std::optional<std::string>& rel,
                    std::string& out)
{
    if (!rel)
    {
        return true;
    }
    out = ReadLoose(path / *rel, kDocumentLimit);
    return !out.empty();
}

bool ReadLooseLocalization(const std::filesystem::path& path, const modding::PackManifest& manifest,
                           ModPack& mod)
{
    if (manifest.localization != kLocalizationAsset)
    {
        return true;
    }
    mod.localization = ReadLoose(path / kLocalizationAsset, runtime::kMaxLocalizationCatalogBytes);
    if (mod.localization.empty())
    {
        return false;
    }
    if (manifest.font == "assets/localization.hex")
    {
        mod.font_hex =
            ReadLoose(path / "assets/localization.hex", runtime::kMaxLocalizationFontBytes);
        return !mod.font_hex.empty();
    }
    return true;
}

bool ReadDevelopmentHybridAssets(const std::filesystem::path& path,
                                 const modding::PackManifest& manifest, ModPack& mod)
{
    const bool theme_ok =
        manifest.theme != "theme.toml" || ReadLooseAsset(path, manifest.theme, mod.theme);
    const bool profile_ok =
        manifest.profile != "profile.toml" || ReadLooseAsset(path, manifest.profile, mod.profile);
    if (!theme_ok || !profile_ok || !ReadLooseLocalization(path, manifest, mod))
    {
        return false;
    }
    mod.font_ui_ttf = ReadFirstLooseFont(
        path, {"fonts/ui.ttf", "fonts/ui.otf", "assets/fonts/ui.ttf", "assets/fonts/ui.otf"});
    mod.font_ui_bold_ttf =
        ReadFirstLooseFont(path, {"fonts/ui_bold.ttf", "fonts/ui_bold.otf",
                                  "assets/fonts/ui_bold.ttf", "assets/fonts/ui_bold.otf"});
    if (!ReadLooseAsset(path, manifest.ui_layout, mod.ui_layout) ||
        !ReadLooseAsset(path, manifest.scaling_rules, mod.scaling_rules) ||
        !ReadLooseAsset(path, manifest.brightmaps, mod.brightmaps) ||
        !ReadLooseAsset(path, manifest.mapping, mod.mapping))
    {
        return false;
    }
    if (!mod.brightmaps.empty() &&
        !LoadBrightmapRules(mod, [&](std::string_view file)
                            { return ReadLoose(path / file, kDocumentLimit); }))
    {
        return false;
    }
    return true;
}

bool HasDevelopmentAuxAssets(const modding::PackManifest& entry) noexcept
{
    return entry.movie || entry.media || entry.ui_layout || entry.scaling_rules ||
           entry.brightmaps || entry.mapping;
}

std::optional<ModPack> ReadDevelopmentPack(const std::filesystem::path& path)
{
    ModPack mod;
    mod.filename = path.filename();
    mod.source_path = path;
    mod.from_archive = false;
    mod.manifest_text = ReadLoose(path / "mod.toml", kManifestLimit);
    auto manifest = modding::ParseCatalogManifest(mod.manifest_text);
    auto* entry = manifest ? std::get_if<modding::PackManifest>(&*manifest) : nullptr;
    if (!entry || !ReadIdentity(*entry, mod))
    {
        return std::nullopt;
    }
    if (entry->script)
    {
        if (!ReadLooseScripts(path / "scripts", mod) ||
            !ReadDevelopmentHybridAssets(path, *entry, mod))
        {
            return std::nullopt;
        }
        mod.mod = std::move(entry->script);
        mod.native = std::move(entry->native);
        return mod;
    }
    if (entry->native)
    {
        mod.native = std::move(entry->native);
        return mod;
    }
    if (!HasDevelopmentAuxAssets(*entry))
    {
        return std::nullopt;
    }
    mod.session_media = entry->movie || entry->media;
    return ReadDevelopmentHybridAssets(path, *entry, mod) ? std::optional{std::move(mod)}
                                                          : std::nullopt;
}

bool IsSessionMedia(std::string_view path)
{
    return path.starts_with("media/xa/") || path.starts_with("media/movies/") ||
           path.starts_with("emi/");
}

std::optional<ModPack> ReadSingle(const PackArchive& pack, modding::PackManifest& manifest,
                                  std::string text, const std::filesystem::path& full_path)
{
    ModPack mod;
    mod.filename = full_path.filename();
    mod.source_path = full_path;
    mod.from_archive = true;
    // Render packs have their own loader. Only disc and movie assets need session VFS slots.
    mod.session_media = std::ranges::any_of(pack.Files(), IsSessionMedia);
    if (!ReadIdentity(manifest, mod))
    {
        return std::nullopt;
    }
    mod.native = std::move(manifest.native);
    if (!manifest.script)
    {
        if (mod.native)
        {
            mod.manifest_text = std::move(text);
            return mod;
        }
        if (manifest.movie || manifest.media)
        {
            mod.manifest_text = std::move(text);
            mod.session_media = mod.session_media || manifest.movie || manifest.media;
            return mod;
        }
        return ReadPayload(pack, manifest, mod) ? std::optional{std::move(mod)} : std::nullopt;
    }
    mod.mod = std::move(manifest.script);
    mod.manifest_text = std::move(text);
    return ReadScripts(pack, mod) && ReadHybridAssets(pack, manifest, mod)
               ? std::optional{std::move(mod)}
               : std::nullopt;
}

std::vector<ModPack> ReadBundle(const PackArchive& pack, const modding::BundleManifest& bundle,
                                const std::filesystem::path& filename)
{
    if (!ValidBundleHeader(bundle) || bundle.entries.empty() ||
        bundle.entries.size() > kMaxCatalogPacks)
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
    auto text = ReadText(*pack, "mod.toml", kManifestLimit);
    auto manifest = modding::ParseCatalogManifest(text);
    if (!manifest)
    {
        return {};
    }
    auto* single = std::get_if<modding::PackManifest>(&*manifest);
    if ((!single || !single->textures) &&
        std::ranges::any_of(pack->Files(),
                            [](std::string_view file)
                            {
                                const auto prefix = TexturePrefix(file);
                                return !prefix.empty() && (prefix != kRenderPrefix ||
                                                           IsCompanionBrightmapFilename(file));
                            }))
    {
        return {};
    }
    if (single)
    {
        if (accept == CatalogFile::Bundle)
        {
            return {};
        }
        auto mod = ReadSingle(*pack, *single, std::move(text), path);
        std::vector<ModPack> mods;
        if (mod)
        {
            mods.push_back(std::move(*mod));
        }
        return mods;
    }
    return accept == CatalogFile::Single
               ? std::vector<ModPack>{}
               : ReadBundle(*pack, std::get<modding::BundleManifest>(*manifest), path.filename());
}

constexpr std::size_t kMaxAssetPathBytes = 256U;
constexpr std::size_t kMaxListedAssets = 4096U;

std::optional<std::string> ReadArchivePackAsset(const std::filesystem::path& archive_path,
                                                std::string_view rel_path, std::size_t max_bytes)
{
    const auto archive = OpenCachedArchive(archive_path);
    if (!archive)
    {
        return std::nullopt;
    }
    const auto size = archive->FileSize(rel_path);
    if (!size || *size > max_bytes)
    {
        return std::nullopt;
    }
    std::string data(static_cast<std::size_t>(*size), '\0');
    if (*size > 0)
    {
        const auto got = archive->Read(rel_path, 0, std::as_writable_bytes(std::span(data)));
        if (!got || *got != data.size())
        {
            return std::nullopt;
        }
    }
    return data;
}

std::optional<std::string> ReadLoosePackAsset(const std::filesystem::path& target,
                                              std::size_t max_bytes)
{
    std::error_code ec;
    const auto st = core::os::LinkStatus(target, ec);
    if (ec || std::filesystem::is_symlink(st) || !std::filesystem::is_regular_file(st))
    {
        return std::nullopt;
    }
    const auto size = std::filesystem::file_size(target, ec);
    if (ec || size > max_bytes)
    {
        return std::nullopt;
    }
    auto input = core::fs::OpenFile(target, "rb");
    if (!input)
    {
        return std::nullopt;
    }
    std::string data(static_cast<std::size_t>(size), '\0');
    if (size > 0 && std::fread(data.data(), 1, data.size(), input.get()) != data.size())
    {
        return std::nullopt;
    }
    return data;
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
        if (!prefix.empty() && !file.starts_with(prefix))
        {
            continue;
        }
        out.emplace_back(file);
        if (out.size() >= kMaxListedAssets)
        {
            break;
        }
    }
    std::ranges::sort(out);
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
        if (out.size() >= kMaxListedAssets)
        {
            break;
        }
    }
    std::ranges::sort(out);
    return out;
}

} // namespace

bool IsSafeAssetPath(std::string_view rel_path) noexcept
{
    return core::fs::IsSafeRelativePath(rel_path, kMaxAssetPathBytes);
}

std::optional<std::string> ReadPackAsset(const ModPack& pack, std::string_view rel_path,
                                         std::size_t max_bytes)
{
    if (pack.source_path.empty() || !IsSafeAssetPath(rel_path))
    {
        return std::nullopt;
    }
    return pack.from_archive ? ReadArchivePackAsset(pack.source_path, rel_path, max_bytes)
                             : ReadLoosePackAsset(pack.source_path / rel_path, max_bytes);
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
    return paths.size() < kMaxCatalogPacks && std::ranges::none_of(
                                                  paths,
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
        if (development && std::filesystem::is_directory(core::os::LinkStatus(path, ec)))
        {
            if (auto mod = ReadDevelopmentPack(path))
            {
                AppendPack(mods, primary_ids, primary_duplicates, std::move(*mod));
            }
            continue;
        }
        if (IsLegacyPackPath(path))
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
