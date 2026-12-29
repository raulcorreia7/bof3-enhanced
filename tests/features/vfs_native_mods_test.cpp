#include "compat/psx/cdrom/disc.h"
#include "compat/psx/cdrom/disc_catalog.h"
#include "engine/assets/asset_source.h"
#include "engine/core/fs/fs.h"
#include "engine/core/log/log.h"
#include "engine/core/math/hash.h"
#include "engine/media/image_decode.h"
#include "engine/modding/native_mod_loader.h"
#include "engine/modding/script/manifest.h"
#include "engine/runtime/game_module_loader.h"
#include "engine/saves/saves.h"
#include "engine/settings/options.h"
#include "sdk/runtime/game.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <doctest.h>
#include <filesystem>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace
{
namespace fs = std::filesystem;

struct TempDir
{
    fs::path path;

    explicit TempDir(std::string_view tag)
    {
        std::error_code ec;
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = fs::temp_directory_path(ec) /
               (std::string("bof3-vfs-test-") + std::string(tag) + "-" + std::to_string(stamp));
        fs::remove_all(path, ec);
        fs::create_directories(path, ec);
    }

    ~TempDir()
    {
        std::error_code ec;
        fs::remove_all(path, ec);
    }

    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
};

void WriteBytes(const fs::path& path, std::span<const std::uint8_t> data)
{
    CHECK(core::fs::EnsureParentDir(path));
    CHECK(core::fs::WriteFileAtomic(path, data));
}

void WriteText(const fs::path& path, std::string_view text)
{
    const auto* ptr = reinterpret_cast<const std::uint8_t*>(text.data());
    WriteBytes(path, {ptr, text.size()});
}

std::uint32_t Crc32(std::span<const std::uint8_t> data) noexcept
{
    std::uint32_t crc = 0xFFFFFFFFU;
    for (const std::uint8_t byte : data)
    {
        crc ^= byte;
        for (int bit = 0; bit < 8; ++bit)
        {
            const std::uint32_t mask = (crc & 1U) != 0U ? 0xEDB88320U : 0U;
            crc = (crc >> 1U) ^ mask;
        }
    }
    return ~crc;
}

void AppendLe16(std::vector<std::uint8_t>& out, std::uint16_t v)
{
    const auto u = static_cast<unsigned>(v);
    out.push_back(static_cast<std::uint8_t>(u & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((u >> 8U) & 0xFFU));
}

void AppendLe32(std::vector<std::uint8_t>& out, std::uint32_t v)
{
    out.push_back(static_cast<std::uint8_t>(v & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((v >> 8U) & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((v >> 16U) & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((v >> 24U) & 0xFFU));
}

struct CentralRecord
{
    std::string_view name;
    std::uint32_t crc = 0U;
    std::uint32_t size = 0U;
    std::uint32_t offset = 0U;
};

CentralRecord AppendLocalFile(std::vector<std::uint8_t>& archive, std::string_view name,
                              std::string_view body)
{
    const auto offset = static_cast<std::uint32_t>(archive.size());
    const auto* ptr = reinterpret_cast<const std::uint8_t*>(body.data());
    const std::span<const std::uint8_t> data(ptr, body.size());
    const std::uint32_t crc = Crc32(data);
    const auto size = static_cast<std::uint32_t>(data.size());
    const auto name_len = static_cast<std::uint16_t>(name.size());

    AppendLe32(archive, 0x04034B50U);
    AppendLe16(archive, 20U);
    AppendLe16(archive, 0U);
    AppendLe16(archive, 0U);
    AppendLe16(archive, 0U);
    AppendLe16(archive, 0U);
    AppendLe32(archive, crc);
    AppendLe32(archive, size);
    AppendLe32(archive, size);
    AppendLe16(archive, name_len);
    AppendLe16(archive, 0U);
    archive.insert(archive.end(), name.begin(), name.end());
    archive.insert(archive.end(), data.begin(), data.end());
    return {name, crc, size, offset};
}

void AppendCentralDirAndEocd(std::vector<std::uint8_t>& archive,
                             std::span<const CentralRecord> records)
{
    const auto cd_offset = static_cast<std::uint32_t>(archive.size());
    for (const auto& rec : records)
    {
        const auto name_len = static_cast<std::uint16_t>(rec.name.size());
        AppendLe32(archive, 0x02014B50U);
        AppendLe16(archive, 20U);
        AppendLe16(archive, 20U);
        AppendLe16(archive, 0U);
        AppendLe16(archive, 0U);
        AppendLe16(archive, 0U);
        AppendLe16(archive, 0U);
        AppendLe32(archive, rec.crc);
        AppendLe32(archive, rec.size);
        AppendLe32(archive, rec.size);
        AppendLe16(archive, name_len);
        AppendLe16(archive, 0U);
        AppendLe16(archive, 0U);
        AppendLe16(archive, 0U);
        AppendLe16(archive, 0U);
        AppendLe32(archive, 0U);
        AppendLe32(archive, rec.offset);
        archive.insert(archive.end(), rec.name.begin(), rec.name.end());
    }
    const auto cd_size = static_cast<std::uint32_t>(archive.size() - cd_offset);
    AppendLe32(archive, 0x06054B50U);
    AppendLe16(archive, 0U);
    AppendLe16(archive, 0U);
    AppendLe16(archive, static_cast<std::uint16_t>(records.size()));
    AppendLe16(archive, static_cast<std::uint16_t>(records.size()));
    AppendLe32(archive, cd_size);
    AppendLe32(archive, cd_offset);
    AppendLe16(archive, 0U);
}

// Writes a minimal uncompressed ZIP/PK4 archive for real PhysFS mount tests.
void WriteStoredPk4(const fs::path& path,
                    std::span<const std::pair<std::string_view, std::string_view>> files)
{
    std::vector<std::uint8_t> archive;
    std::vector<CentralRecord> records;
    for (const auto& [name, body] : files)
    {
        records.push_back(AppendLocalFile(archive, name, body));
    }
    AppendCentralDirAndEocd(archive, records);
    WriteBytes(path, archive);
}

std::string AsString(const std::vector<std::uint8_t>& bytes)
{
    return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

class FakeDisc final : public psx::IDiscSource
{
public:
    FakeDisc()
    {
        m_sector.fill(0x5AU);
        std::ranges::copy(psx::kSectorSync, m_sector.begin());
    }

    std::optional<psx::DiscFile> Find(std::string_view path) override
    {
        if (psx::NormalizeDiscPath(path) == "LOGO/MOVIE.STR")
        {
            return psx::DiscFile{.lba = 13U, .size = psx::kSectorSize * 2U};
        }
        if (psx::NormalizeDiscPath(path) == "BIN/AREA001.EMI")
        {
            return psx::DiscFile{.lba = 10U, .size = psx::kSectorSize * 2U};
        }
        return std::nullopt;
    }

    bool ReadSector(std::uint32_t lba, std::uint8_t* raw) override
    {
        if (raw == nullptr || lba > 20U)
        {
            return false;
        }
        std::memcpy(raw, m_sector.data(), m_sector.size());
        return true;
    }

    [[nodiscard]] std::string Describe() const override { return "fake-disc"; }

private:
    std::array<std::uint8_t, psx::kRawSectorSize> m_sector{};
};

void CheckLooseAndPk4Reads(runtime::AssetSource& vfs)
{
    const auto cfg = vfs.ReadAll("data/config.txt");
    CHECK(cfg.has_value());
    if (cfg)
    {
        CHECK(AsString(*cfg) == "from-loose-mods");
    }

    const auto lang = vfs.ReadAll("assets/localizations/pt.toml");
    CHECK(lang.has_value());
    if (lang)
    {
        CHECK(AsString(*lang) == "locale = \"pt\"");
    }

    // Clean emi/<archive>/<entry> override lookup hook.
    const auto emi = vfs.FindEmiOverride("BIN/AREA001.EMI", 0U);
    CHECK(emi.has_value());
    if (emi)
    {
        CHECK(AsString(*emi) == "pk4-emi-entry");
    }
}

void TestAssetSourceLooseAndPk4Overrides()
{
    const TempDir tmp("vfs");
    const fs::path mods_dir = tmp.path / "mods";
    const fs::path langs_dir = tmp.path / "languages";

    const std::array<std::pair<std::string_view, std::string_view>, 2> base_files{{
        {"data/config.txt", "from-base-pk4"},
        {"emi/bin/area001.emi/0", "pk4-emi-entry"},
    }};
    WriteStoredPk4(mods_dir / "01-base.zip", base_files);

    const std::array<std::pair<std::string_view, std::string_view>, 1> patch_files{{
        {"data/config.txt", "from-patch-pk4"},
    }};
    WriteStoredPk4(mods_dir / "02-patch.pk4", patch_files);

    // Loose file in mods/ overrides both .zip and legacy .pk4 archives.
    WriteText(mods_dir / "data/config.txt", "from-loose-mods");

    // Languages pack mounted cleanly (.zip takes precedence over legacy .pk4).
    const std::array<std::pair<std::string_view, std::string_view>, 1> lang_files{{
        {"assets/localizations/pt.toml", "locale = \"pt\""},
    }};
    const std::array<std::pair<std::string_view, std::string_view>, 1> legacy_lang_files{{
        {"assets/localizations/pt.toml", "locale = \"pt-legacy\""},
    }};
    WriteStoredPk4(langs_dir / "languages.zip", lang_files);
    WriteStoredPk4(langs_dir / "languages.pk4", legacy_lang_files);

    const std::array<std::pair<std::string_view, std::string_view>, 1> locale_zip_files{{
        {"assets/localizations/es.toml", "locale = \"es-zip\""},
    }};
    const std::array<std::pair<std::string_view, std::string_view>, 1> locale_pk4_files{{
        {"assets/localizations/es.toml", "locale = \"es-legacy\""},
    }};
    const std::array<std::pair<std::string_view, std::string_view>, 1> legacy_only_locale{{
        {"assets/localizations/fr.toml", "locale = \"fr-legacy\""},
    }};
    WriteStoredPk4(langs_dir / "bof3-locale-es.zip", locale_zip_files);
    WriteStoredPk4(langs_dir / "bof3-locale-es.pk4", locale_pk4_files);
    WriteStoredPk4(langs_dir / "bof3-locale-fr.pk4", legacy_only_locale);

    runtime::AssetSource vfs(runtime::AssetLimits{.max_file_size = 1024U, .max_mounts = 32U});
    CHECK(vfs.MountModsDirectory(mods_dir) == 3U);
    CHECK(vfs.MountLanguages(langs_dir));
    CheckLooseAndPk4Reads(vfs);
    const auto es = vfs.ReadAll("assets/localizations/es.toml");
    CHECK(es.has_value());
    if (es)
    {
        CHECK(AsString(*es) == "locale = \"es-zip\"");
    }
    const auto fr = vfs.ReadAll("assets/localizations/fr.toml");
    CHECK(fr.has_value());
    if (fr)
    {
        CHECK(AsString(*fr) == "locale = \"fr-legacy\"");
    }

    // Bounded read (zip-bomb / size cap protection).
    WriteText(mods_dir / "data/oversize.bin", std::string(2048U, 'X'));
    CHECK(!vfs.ReadAll("data/oversize.bin").has_value());
    CHECK(!vfs.ReadAll("data/config.txt", 4U).has_value());
}

void TestDisabledModsNotMountedByEnabledPacks()
{
    const TempDir tmp("enabled-only");
    const fs::path mods_dir = tmp.path / "mods";

    const std::array<std::pair<std::string_view, std::string_view>, 2> enabled_files{{
        {"data/active.txt", "enabled-value"},
        {"emi/bin/area001.emi/0", "enabled-emi"},
    }};
    const fs::path enabled_pk4 = mods_dir / "enabled.zip";
    WriteStoredPk4(enabled_pk4, enabled_files);

    const std::array<std::pair<std::string_view, std::string_view>, 2> disabled_files{{
        {"data/disabled.txt", "disabled-secret"},
        {"emi/bin/area001.emi/0", "disabled-override"},
    }};
    WriteStoredPk4(mods_dir / "disabled.zip", disabled_files);

    // Loose override file sitting in mods/ must NOT leak when mounting only enabled packs.
    WriteText(mods_dir / "emi/bin/area001.emi/0", "loose-disabled-override");

    runtime::AssetSource vfs;
    const std::array<fs::path, 1> enabled_list = {enabled_pk4};
    CHECK(vfs.MountEnabledPacks(enabled_list) == 1U);

    const auto active = vfs.ReadAll("data/active.txt");
    CHECK(active.has_value());
    if (active)
    {
        CHECK(AsString(*active) == "enabled-value");
    }
    CHECK(!vfs.Exists("data/disabled.txt"));
    CHECK(!vfs.ReadAll("data/disabled.txt").has_value());

    const auto emi = vfs.FindEmiOverride("BIN/AREA001.EMI", 0U);
    CHECK(emi.has_value());
    if (emi)
    {
        CHECK(AsString(*emi) == "enabled-emi");
    }
}

void TestAssetSourcePathTraversalRejection()
{
    CHECK(!runtime::AssetSource::NormalizePath("").has_value());
    CHECK(!runtime::AssetSource::NormalizePath("/etc/passwd").has_value());
    CHECK(!runtime::AssetSource::NormalizePath("\\windows\\system32").has_value());
    CHECK(!runtime::AssetSource::NormalizePath("../secret.txt").has_value());
    CHECK(!runtime::AssetSource::NormalizePath("mods/../../secret.txt").has_value());
    CHECK(!runtime::AssetSource::NormalizePath("mods/./file.txt").has_value());
    CHECK(!runtime::AssetSource::NormalizePath("C:file.txt").has_value());
    CHECK(!runtime::AssetSource::NormalizePath("a/b/").has_value());
    CHECK(runtime::AssetSource::NormalizePath("BIN\\AREA001.EMI;1") == "BIN/AREA001.EMI");
    CHECK(runtime::AssetSource::EmiOverridePath("BIN/AREA001.EMI", 3U) == "emi/bin/area001.emi/3");
    CHECK(!runtime::AssetSource::EmiOverridePath("../AREA001.EMI", 0U).has_value());

    const TempDir tmp("traversal");
    WriteText(tmp.path / "secret.txt", "top-secret");
    const fs::path mods_dir = tmp.path / "mods";
    WriteText(mods_dir / "ok.txt", "allowed");

    runtime::AssetSource vfs;
    CHECK(vfs.Mount(mods_dir));
    CHECK(vfs.Exists("ok.txt"));
    CHECK(!vfs.Exists("../secret.txt"));
    CHECK(!vfs.ReadAll("../secret.txt").has_value());
    CHECK(!vfs.ReadAll("/etc/passwd").has_value());
}

void TestSharedXaAndEmiMount()
{
    TempDir temp("xa");
    auto raw = std::make_unique<FakeDisc>();
    std::array<std::uint8_t, psx::kRawSectorSize> sector{};
    CHECK(raw->ReadSector(14U, sector.data()));
    const auto key = std::format("media/xa/logo/movie.str/00000001-{:016x}.s16le",
                                 core::hash::Fnv1a64(std::span(sector).last(psx::kXaSectorSize)));
    const std::string audio(8064, 'a');
    const std::string graphic(psx::kSectorSize, 'b');
    const std::array<std::pair<std::string_view, std::string_view>, 3> files{
        {
            {"media/xa/pcm16-v1", "1"},
            {key, audio},
            {"emi/bin/area001.emi/0", graphic},
        },
    };
    const auto path = temp.path / "media.zip";
    WriteStoredPk4(path, files);
    auto vfs = std::make_shared<runtime::AssetSource>();
    CHECK(vfs->Mount(path));
    runtime::Game game{};
    constexpr std::array kCatalog{
        psx::DiscCatalogEntry{"LOGO/MOVIE.STR", 13U, psx::kXaSectorSize * 2U, "", true},
    };
    game.catalog.files = kCatalog;
    game.resolve_asset = [](const char*, std::size_t, std::size_t, const std::uint8_t*, std::size_t,
                            std::uint32_t* offset, std::uint32_t* size) noexcept
    {
        *offset = 0;
        *size = psx::kSectorSize;
        return true;
    };
    auto disc = runtime::WrapDiscWithEmiOverrides(
        std::move(raw), [&game]() -> const runtime::Game& { return game; }, vfs, false);
    CHECK(AsString(disc->XaPcm(14U, sector)) == audio);
    CHECK(disc->XaPcm(13U, sector).empty());
    sector.back() ^= 1U;
    CHECK(disc->XaPcm(14U, sector).empty());
    CHECK(disc->ReadSector(14U, sector.data()));
    CHECK(sector.back() == 0x5AU);
    CHECK(disc->Find("BIN/AREA001.EMI").has_value());
    CHECK(disc->ReadSector(10U, sector.data()));
    CHECK(sector[psx::kSectorDataOffset] == 'b');

    game.resolve_asset = nullptr;
    disc->BindSlotLbas({});
    CHECK(disc->Find("BIN/AREA001.EMI").has_value());
    CHECK(disc->ReadSector(10U, sector.data()));
    CHECK(sector[psx::kSectorDataOffset] == 0x5AU);
}

void TestVanillaDiscDeterminismBypass()
{
    auto vfs = std::make_shared<runtime::AssetSource>();
    runtime::Game game{};
    game.resolve_asset = [](const char*, std::size_t, std::size_t, const std::uint8_t*, std::size_t,
                            std::uint32_t* offset, std::uint32_t* size) noexcept -> bool
    {
        *offset = psx::kSectorSize;
        *size = psx::kSectorSize;
        return true;
    };

    auto raw_disc = std::make_unique<FakeDisc>();
    const psx::IDiscSource* raw_ptr = raw_disc.get();

    // --vanilla MUST return the exact underlying DiscSource untouched.
    auto vanilla_disc = runtime::WrapDiscWithEmiOverrides(std::move(raw_disc), game, vfs, true);
    CHECK(vanilla_disc.get() == raw_ptr);

    std::array<std::uint8_t, psx::kRawSectorSize> sector{};
    CHECK(vanilla_disc->ReadSector(10U, sector.data()));
    CHECK(std::ranges::equal(std::span(sector).first(psx::kSectorSync.size()), psx::kSectorSync));
    CHECK(sector[psx::kSectorDataOffset] == 0x5AU);
}

void TestImageDecodeSeam()
{
    // Minimal valid 1x1 red RGBA PNG (69 bytes).
    static constexpr std::array<std::uint8_t, 69> kRed1x1PNG = {
        0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48,
        0x44, 0x52, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01, 0x08, 0x06, 0x00, 0x00,
        0x00, 0x1F, 0x15, 0xC4, 0x89, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x44, 0x41, 0x54, 0x78,
        0x9C, 0x63, 0xF8, 0xCF, 0xC0, 0xF0, 0x1F, 0x00, 0x05, 0x00, 0x01, 0xFF, 0x89, 0x99,
        0x3D, 0x1D, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE, 0x42, 0x60,
    };
    // Note: fix last byte of IEND CRC (0x82) using a full 70-byte valid PNG.
    std::vector<std::uint8_t> png(kRed1x1PNG.begin(), kRed1x1PNG.end());
    png.push_back(0x82U);

    CHECK(platform::media::ActiveImageDecoderBackend() !=
          platform::media::ImageDecoderBackend::None);
    const auto decoded = platform::media::DecodeRgba(png);
    CHECK(decoded.has_value());
    if (!decoded)
    {
        return;
    }
    const auto& img = *decoded;
    CHECK(img.width == 1);
    CHECK(img.height == 1);
    CHECK(img.rgba.size() == 4U);
    CHECK(img.rgba[0] == 255U);
    CHECK(img.rgba[1] == 0U);
    CHECK(img.rgba[2] == 0U);
    CHECK(img.rgba[3] == 255U);

    // Reject corrupt payload and oversized limits.
    const std::array<std::uint8_t, 8> garbage = {1, 2, 3, 4, 5, 6, 7, 8};
    CHECK(!platform::media::DecodeRgba(garbage).has_value());
    CHECK(!platform::media::DecodeRgba(png, {.max_width = 0, .max_height = 0, .max_pixels = 0})
               .has_value());
}

void TestGameModuleCliValidation()
{
    std::array<char*, 3> valid_argv = {
        const_cast<char*>("bof3-enhanced"),
        const_cast<char*>("--game-module"),
        const_cast<char*>("/tmp/custom_game.so"),
    };
    const runtime::Options ok_opts =
        runtime::ParseOptions(static_cast<int>(valid_argv.size()), valid_argv.data());
    CHECK(ok_opts.parse_error.empty());
    CHECK(ok_opts.game_module == "/tmp/custom_game.so");

    std::array<char*, 2> empty_argv = {
        const_cast<char*>("bof3-enhanced"),
        const_cast<char*>("--game-module="),
    };
    const runtime::Options bad_opts =
        runtime::ParseOptions(static_cast<int>(empty_argv.size()), empty_argv.data());
    CHECK(!bad_opts.parse_error.empty());

    // CLI override takes precedence over default game.so resolution.
    const fs::path resolved =
        runtime::LoadedGameModule::ResolvePath("/opt/bof3/bof3-enhanced", "/tmp/custom_game.so");
    CHECK(resolved == "/tmp/custom_game.so");
}

constexpr std::size_t kTableOffset = 1024UZ * 1024;
const std::string kTableData = std::string(kTableOffset, 'x') + std::string("a\0b", 3);
bool s_mock_open_called = false;
bool s_mock_shutdown_called = false;

bool MockNativeModInit(const modding::NativeModHost* host, modding::NativeModDescriptor* out)
{
    if (host == nullptr || out == nullptr || host->magic != modding::kNativeModMagic ||
        host->abi_version != modding::kNativeModABIVersion)
    {
        return false;
    }
#ifdef ENHANCED_PK4
    std::uint64_t size = 0;
    std::size_t read = 0;
    std::array<char, 4> tail{};
    const auto* context = host->asset_context;
    if (host->struct_size < sizeof(*host) || !host->asset_size || !host->read_asset ||
        !host->asset_size(context, "data/table.bin", &size) || size != kTableData.size() ||
        !host->read_asset(context, "data/table.bin", kTableOffset, tail.data(), tail.size(),
                          &read) ||
        read != 3U || std::string_view(tail.data(), read) != std::string_view("a\0b", 3) ||
        host->asset_size(context, "../table.bin", &size) ||
        host->read_asset(context, "/data/table.bin", 0, tail.data(), tail.size(), &read))
    {
        return false;
    }
#endif
    out->magic = modding::kNativeModMagic;
    out->abi_version = modding::kNativeModABIVersion;
    out->struct_size = sizeof(modding::NativeModDescriptor);
    out->plugin_name = "mock-native-plugin";
    out->plugin_version = "1.0.0";
    out->on_shutdown = []() noexcept { s_mock_shutdown_called = true; };
    return true;
}

bool MockNativeModInvalidDescriptorInit(const modding::NativeModHost* host,
                                        modding::NativeModDescriptor* out)
{
    if (host == nullptr || out == nullptr)
    {
        return false;
    }
    // init succeeds and acquires state, but the descriptor fails validation afterwards.
    out->on_shutdown = []() noexcept { s_mock_shutdown_called = true; };
    return true;
}

void TestNativeModInvalidDescriptorRunsShutdown(const fs::path& mod_root,
                                                const modding::NativePluginSpec& spec)
{
    const runtime::SharedLibraryOps mock_ops{
        .open = [](const fs::path&, std::string&) -> void*
        {
            s_mock_open_called = true;
            static int s_token = 7;
            return &s_token;
        },
        .find_function = [](void*, const char*,
                            std::string&) -> runtime::SharedLibraryOps::FunctionPtr
        {
            return reinterpret_cast<runtime::SharedLibraryOps::FunctionPtr>(
                &MockNativeModInvalidDescriptorInit);
        },
        .close = [](void*) noexcept {},
    };
    s_mock_open_called = false;
    s_mock_shutdown_called = false;
    std::string error;
    const auto loaded = modding::LoadedNativeMod::Load(
        mod_root, "custom-hook", spec,
        {.allow_native_mods = true, .vanilla = false, .from_untrusted_pack = false}, mock_ops,
        error);
    CHECK(!loaded.has_value());
    CHECK(s_mock_open_called);
    CHECK(s_mock_shutdown_called);
    CHECK(error.contains("magic mismatch"));
}

void TestNativeModTrustGatePolicies(const fs::path& mod_root, const modding::NativePluginSpec& spec,
                                    const runtime::SharedLibraryOps& mock_ops)
{
    // 1. Default policy (no --allow-native-mods): STRICTLY REFUSED, ops.open NEVER called.
    s_mock_open_called = false;
    std::string error;
    const auto blocked_default = modding::LoadedNativeMod::Load(
        mod_root, "custom-hook", spec,
        {.allow_native_mods = false, .vanilla = false, .from_untrusted_pack = false}, mock_ops,
        error);
    CHECK(!blocked_default.has_value());
    CHECK(!s_mock_open_called);
    CHECK(error.contains("--allow-native-mods"));

    // 2. Untrusted Mod Store .pk4 pack: STRICTLY REFUSED even if --allow-native-mods is passed.
    s_mock_open_called = false;
    const auto blocked_pk4 = modding::LoadedNativeMod::Load(
        mod_root, "custom-hook", spec,
        {.allow_native_mods = true, .vanilla = false, .from_untrusted_pack = true}, mock_ops,
        error);
    CHECK(!blocked_pk4.has_value());
    CHECK(!s_mock_open_called);

    // 3. --vanilla mode: STRICTLY REFUSED even if --allow-native-mods is passed.
    s_mock_open_called = false;
    const auto blocked_vanilla = modding::LoadedNativeMod::Load(
        mod_root, "custom-hook", spec,
        {.allow_native_mods = true, .vanilla = true, .from_untrusted_pack = false}, mock_ops,
        error);
    CHECK(!blocked_vanilla.has_value());
    CHECK(!s_mock_open_called);
}

void TestNativeModLoadSuccessAndCli(const fs::path& mod_root, const modding::NativePluginSpec& spec,
                                    const runtime::SharedLibraryOps& mock_ops)
{
    s_mock_open_called = false;
    s_mock_shutdown_called = false;
    std::string error;
    {
        const auto loaded = modding::LoadedNativeMod::Load(
            mod_root, "custom-hook", spec,
            {.allow_native_mods = true, .vanilla = false, .from_untrusted_pack = false}, mock_ops,
            error);
        CHECK(loaded.has_value());
        if (!loaded)
        {
            return;
        }
        const auto& mod = *loaded;
        CHECK(s_mock_open_called);
        CHECK(std::string_view(mod.PluginName()) == "mock-native-plugin");
    }
    CHECK(s_mock_shutdown_called);

    std::array<char*, 2> opt_argv = {
        const_cast<char*>("bof3-enhanced"),
        const_cast<char*>("--allow-native-mods"),
    };
    const runtime::Options opts =
        runtime::ParseOptions(static_cast<int>(opt_argv.size()), opt_argv.data());
    CHECK(opts.parse_error.empty());
    CHECK(opts.allow_native_mods);
}

std::optional<modding::NativePluginSpec> ParseNativeSpec(std::string_view manifest)
{
    const auto parsed = modding::ParseCatalogManifest(manifest);
    CHECK(parsed.has_value());
    if (!parsed)
    {
        return std::nullopt;
    }
    const auto* pack = std::get_if<modding::PackManifest>(&*parsed);
    CHECK(pack != nullptr);
    if (pack == nullptr)
    {
        return std::nullopt;
    }
    CHECK(pack->native.has_value());
    if (!pack->native)
    {
        return std::nullopt;
    }
    return pack->native;
}

void TestAllowNativeModsTrustGate()
{
    const std::string_view manifest_toml = "api_version = 1\n"
                                           "id = \"custom-hook\"\n"
                                           "name = \"Custom Hook\"\n"
                                           "[native]\n"
                                           "library = \"native/hook.so\"\n"
                                           "entry = \"EngineNativeModInit\"\n";
    const auto parsed_spec = ParseNativeSpec(manifest_toml);
    CHECK(parsed_spec.has_value());
    if (!parsed_spec)
    {
        return;
    }
    const auto& native_spec = *parsed_spec;
    CHECK(native_spec.library == "native/hook.so");

    const std::string_view bad_manifest = "api_version = 1\n"
                                          "id = \"bad-hook\"\n"
                                          "name = \"Bad Hook\"\n"
                                          "[native]\n"
                                          "library = \"../evil.so\"\n";
    CHECK(!modding::ParseCatalogManifest(bad_manifest).has_value());

    const TempDir tmp("native-mod");
    const fs::path mod_root = tmp.path / "custom-hook";
    WriteText(mod_root / "native/hook.so", "fake-elf-binary");
    WriteText(mod_root / "data/table.bin", kTableData);

    const runtime::SharedLibraryOps mock_ops{
        .open = [](const fs::path&, std::string&) -> void*
        {
            s_mock_open_called = true;
            static int s_token = 42;
            return &s_token;
        },
        .find_function = [](void*, const char*,
                            std::string&) -> runtime::SharedLibraryOps::FunctionPtr
        { return reinterpret_cast<runtime::SharedLibraryOps::FunctionPtr>(&MockNativeModInit); },
        .close = [](void*) noexcept {},
    };

    TestNativeModTrustGatePolicies(mod_root, native_spec, mock_ops);
    TestNativeModLoadSuccessAndCli(mod_root, native_spec, mock_ops);
    TestNativeModInvalidDescriptorRunsShutdown(mod_root, native_spec);
}

#ifdef ENHANCED_PK4
void VerifyPk4NativeExtractAndLoad(const modding::NativeExtractRequest& req,
                                   const modding::NativePluginSpec& native_spec,
                                   const modding::NativeModPolicy& ok_policy, std::string_view sha)
{
    std::string error;
    const auto extracted = modding::ExtractNativeModFromPk4(req, ok_policy, error);
    CHECK(extracted.has_value());
    if (!extracted)
    {
        return;
    }
    const fs::path& path = *extracted;
    CHECK(fs::exists(path));
    CHECK(path.parent_path().filename() == sha);
    std::error_code ec;
    const auto perms = fs::status(path.parent_path(), ec).permissions() & fs::perms::mask;
  #ifndef _WIN32
    CHECK_FALSE(static_cast<bool>(ec));
    CHECK(perms == fs::perms::owner_all);
  #else
    CHECK_FALSE(static_cast<bool>(ec));
    CHECK((perms & fs::perms::owner_all) == fs::perms::owner_all);
  #endif
    const auto cached = modding::ExtractNativeModFromPk4(req, ok_policy, error);
    CHECK(cached.has_value());
    if (cached)
    {
        CHECK(*cached == path);
    }

    const runtime::SharedLibraryOps mock_ops{
        .open = [](const fs::path&, std::string&) -> void*
        {
            static int s_tok = 9;
            return &s_tok;
        },
        .find_function = [](void*, const char*,
                            std::string&) -> runtime::SharedLibraryOps::FunctionPtr
        { return reinterpret_cast<runtime::SharedLibraryOps::FunctionPtr>(&MockNativeModInit); },
        .close = [](void*) noexcept {},
    };
    const auto loaded = modding::LoadedNativeMod::LoadFromPk4(
        req.archive_path, req.cache_root, "pk4-hook", native_spec, ok_policy, mock_ops, error);
    CHECK(loaded.has_value());
}
#endif

void CheckPk4NativePolicyRejections(const modding::NativeExtractRequest& req)
{
    std::string error;
    const std::array<modding::NativeModPolicy, 4> blocked{{
        {.allow_native_mods = false, .vanilla = false, .hardcore = false},
        {.allow_native_mods = true, .vanilla = true, .hardcore = false},
        {.allow_native_mods = true, .vanilla = false, .hardcore = true},
        {.allow_native_mods = true,
         .vanilla = false,
         .from_untrusted_pack = true,
         .hardcore = false},
    }};
    for (const auto& policy : blocked)
    {
        CHECK(!modding::ExtractNativeModFromPk4(req, policy, error).has_value());
    }
}

void TestPk4NativeExtractionAndHardcoreGate()
{
    const TempDir tmp("pk4-native");
    const std::string entry = modding::DefaultPk4NativeEntryPath();
    const std::string_view payload = "fake-native-pk4-binary-payload";
    const std::string sha = runtime::ComputeTogglesDigest(payload);
    const std::string manifest =
        std::string("api_version = 1\nid = \"pk4-hook\"\nname = \"PK4 Hook\"\n[native]\n"
                    "entry = \"EngineNativeModInit\"\n[native.platforms]\n\"") +
        std::string(modding::CurrentNativePlatform()) + "\" = \"" + sha + "\"\n";
    const auto parsed_spec = ParseNativeSpec(manifest);
    CHECK(parsed_spec.has_value());
    if (!parsed_spec)
    {
        return;
    }
    const auto& native_spec = *parsed_spec;

    const fs::path pk4 = tmp.path / "pk4-hook.zip";
    const std::array<std::pair<std::string_view, std::string_view>, 3> files{{
        {"mod.toml", manifest},
        {entry, payload},
        {"data/table.bin", kTableData},
    }};
    WriteStoredPk4(pk4, files);
    const modding::NativeExtractRequest req{
        .archive_path = pk4,
        .cache_root = tmp.path / "cache",
        .mod_id = "pk4-hook",
        .entry_path = entry,
        .expected_sha256 = sha,
    };
    CheckPk4NativePolicyRejections(req);
    modding::NativeExtractRequest bad_sha = req;
    bad_sha.expected_sha256 = "0000000000000000000000000000000000000000000000000000000000000000";
    const modding::NativeModPolicy ok_policy{.allow_native_mods = true,
                                             .vanilla = false,
                                             .from_untrusted_pack = false,
                                             .hardcore = false};
    std::string error;
    CHECK(!modding::ExtractNativeModFromPk4(bad_sha, ok_policy, error).has_value());
#ifdef ENHANCED_PK4
    VerifyPk4NativeExtractAndLoad(req, native_spec, ok_policy, sha);
#else
    (void)native_spec;
#endif
}

TEST_CASE("vfs_native_mods: asset source and native mod loading")
{
    core::Log::SetStderr(false);
    TestAssetSourceLooseAndPk4Overrides();
    TestDisabledModsNotMountedByEnabledPacks();
    TestAssetSourcePathTraversalRejection();
    TestSharedXaAndEmiMount();
    TestVanillaDiscDeterminismBypass();
    TestImageDecodeSeam();
    TestGameModuleCliValidation();
    TestAllowNativeModsTrustGate();
    TestPk4NativeExtractionAndHardcoreGate();
    core::Log::SetStderr(true);
}
} // namespace
