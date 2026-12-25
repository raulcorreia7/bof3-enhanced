#include "console/cdrom/disc.h"

#include "../suite.h"
#include "engine/assets/asset_mount.h"
#include "engine/assets/pack_archive.h"
#ifdef ENGINE_TEXTURE_PACK
  #include "console/gpu/video.h"

  #include "engine/media/textures.h"
  #include "platform/video/render_overrides.h"
  #include "platform/video/texture_source.h"
#endif
#include "engine/settings/options.h"
#include "features/mods/mod_manager.h"
#include "runtime/game.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace
{
runtime::Options Parse(std::vector<std::string> args)
{
    std::vector<char*> argv;
    argv.reserve(args.size());
    for (auto& arg : args)
    {
        argv.push_back(arg.data());
    }
    return runtime::ParseOptions(static_cast<int>(argv.size()), argv.data());
}

#ifdef ENGINE_TEXTURE_PACK
bool ResolveTexture(platform::gfx::ITextureSource& source, std::uint32_t expected,
                    bool mask = false)
{
    constexpr std::array<std::uint32_t, 1> kOriginal{0xFF030201U};
    std::array<std::uint32_t, 16> output{};
    bool authored = true;
    const bool found = source.Resolve(1, 1, {.authored_brightmap = &authored}, kOriginal, output);
    return found == (expected != 0U) && authored == mask && output.back() == expected &&
           output.front() == (mask ? 0U : expected);
}

bool MotionLayers()
{
    using Paths = std::array<std::filesystem::path, 1>;
    const Paths mixed{"mixed.pk4"};
    auto audio = Parse({"game", "--pack", "audio.pk4"});
    auto source = runtime::CreateTextureSource(audio, false);
    if (!audio.pack_files || audio.pack_files->Archives().front().use_count() != 1 ||
        source->HasItemIcons() || !ResolveTexture(*source, 0U))
    {
        return false;
    }

    auto base = Parse({"game", "--pack", "motion.pk4", "--pack", "audio.pk4"});
    source = runtime::CreateTextureSource(base, false, mixed);
    constexpr std::uint32_t kMixed = 0xC0332211U;
    if (!source->HasItemIcons() || source->SpriteOffsetFor(nullptr).x != -5 ||
        !ResolveTexture(*source, kMixed, true) || source->SetModPacks(mixed))
    {
        return false;
    }
    std::array<std::uint32_t, 64> tile{};
    std::array<std::uint32_t, 1024> icon{};
    if (!source->Resolve(8, 8, {.item_key = 0x307}, tile, icon) || icon.front() != 0xFF030201U)
    {
        return false;
    }
    if (!source->SetModPacks(Paths{"changed.pk4"}) || source->HasItemIcons() ||
        source->SpriteOffsetFor(nullptr).x != -5 || !ResolveTexture(*source, 0xFF010203U))
    {
        return false;
    }
    auto mod_only = runtime::CreateTextureSource({}, false, mixed);
    return mod_only->SpriteOffsetFor(nullptr).x == 0 && ResolveTexture(*mod_only, kMixed, true);
}

bool TextureLayers()
{
    using Paths = std::array<std::filesystem::path, 1>;
    constexpr std::uint32_t kMixed = 0xC0332211U;
    auto explicit_pack = Parse({"game", "--pack", "mixed.pk4"});
    auto source = runtime::CreateTextureSource(explicit_pack, false);
    if (!explicit_pack.pack_files ||
        explicit_pack.pack_files->Archives().front().use_count() != 2 ||
        source->SpriteOffsetFor(nullptr).x != 7 || !ResolveTexture(*source, kMixed, true))
    {
        return false;
    }
    explicit_pack = {};
    for (const auto* path : {"directory.pk4", "blocked.pk4"})
    {
        if (!source->SetModPacks(Paths{path}) || !ResolveTexture(*source, 0U))
        {
            return false;
        }
    }
    return source->SetModPacks(Paths{"raw.pk4"}) && ResolveTexture(*source, 0xFF070605U) &&
           source->SetModPacks({}) && source->SpriteOffsetFor(nullptr).x == 7 &&
           ResolveTexture(*source, kMixed, true);
}

bool CompanionPbrAndRenderTOML()
{
    using Paths = std::array<std::filesystem::path, 1>;
    auto mod_only = runtime::CreateTextureSource({}, false, Paths{"companion.pk4"});
    constexpr std::array<std::uint32_t, 1> kOriginal{0xFF030201U};
    std::array<std::uint32_t, 16> output{};
    std::vector<std::uint32_t> normals;
    std::vector<std::uint32_t> orm;
    bool authored = false;
    bool has_normal = false;
    bool has_orm = false;
    bool companion_only = false;
    const bool found = mod_only->Resolve(1, 1,
                                         {.authored_brightmap = &authored,
                                          .raw_vram_hash = 0xDEADBEEFULL,
                                          .normal_rgba = &normals,
                                          .orm_rgba = &orm,
                                          .has_normal = &has_normal,
                                          .has_orm = &has_orm,
                                          .companion_only = &companion_only},
                                         kOriginal, output);
    const auto atmo = platform::gfx::GetEffectiveRenderAtmosphere();
    const auto spell = platform::gfx::ResolveRenderSpellRule(0x16DU);
    const auto mat =
        platform::gfx::ResolveRenderMaterialForClass(platform::gfx::MaterialSurfaceClass::Ground);
    const bool ok =
        found && companion_only && authored && has_normal && has_orm && normals.size() == 16U &&
        orm.size() == 16U && (normals.front() & 0x00FFFFFFU) == 0x00FF8080U &&
        atmo.fog_density.has_value() && *atmo.fog_density > 0.2F && spell.has_value() &&
        spell->suppress.has_value() && !*spell->suppress && mat.active && mat.roughness < 0.5F;
    platform::gfx::SetPackRenderOverrides({});
    return ok;
}
#endif

bool Profiles()
{
    const auto options = Parse(
        {"game", "--config", "pack:profile.toml", "--pack", "base.pk4", "--pack=override.pk4"});
    if (!options.parse_error.empty() || !options.pack_files ||
        !runtime::ResolveConfigPath(options, "user", "settings").empty())
    {
        return false;
    }
    constexpr unsigned kOverrideWidth = 800;
    const auto settings = runtime::ReadLaunchSettings(options, {});
    if (settings.window_width != kOverrideWidth || !settings.disc.empty() ||
        settings.memcard_slot1 != runtime::Settings{}.memcard_slot1)
    {
        return false;
    }
    std::array<std::byte, 2> bytes{};
    constexpr std::byte kLast{0xff};
    const runtime::PackSet& files = *options.pack_files;
    const auto read = files.Read("DATA\\FILE.EMI;1", 1, bytes);
    return read && *read == bytes.size() && bytes.front() == std::byte{1} && bytes.back() == kLast;
}

runtime::Game AssetGame()
{
    runtime::Game game;
    game.resolve_asset = [](std::string_view path, std::size_t entry, std::span<const std::uint8_t>,
                            std::uint32_t& offset, std::uint32_t& size)
    {
        offset = psx::kSectorSize;
        constexpr std::uint32_t kPayloadSize = 3;
        size = kPayloadSize;
        return path == "BIN/PAGE" && entry == 1;
    };
    return game;
}

bool VirtualReads()
{
    auto game = AssetGame();
    std::vector<runtime::AssetReplacement> entries;
    if (runtime::ReadAssets("bad", entries) || !runtime::ReadAssets("loose", entries) ||
        entries.size() != 1)
    {
        return false;
    }
    auto disc = psx::OpenExtractedTree("disc", "BOOT");
    std::string hash;
    std::string error;
    const auto mount = [&] { return runtime::MountAssets(game, disc, entries, hash, error); };
    if (!disc)
    {
        return false;
    }
    const auto file = disc->TimingExtent("BIN/PAGE");
    std::array<std::uint8_t, psx::kRawSectorSize> before{};
    std::array<std::uint8_t, psx::kRawSectorSize> after{};
    if (!file || !disc->ReadSector(file->lba + 1U, before.data()))
    {
        return false;
    }
    entries.front().bytes = {'a', 'b', 'c'};
    if (!mount() || !disc->ReadSector(file->lba + 1U, after.data()) || before != after)
    {
        return false;
    }
    const auto timing = disc->TimingExtent("BIN/PAGE");
    if (!timing || timing->lba != file->lba || timing->size != file->size)
    {
        return false;
    }
    entries.push_back(entries.front());
    entries.back().entry = 2;
    game.resolve_asset = [](std::string_view, std::size_t, std::span<const std::uint8_t>,
                            std::uint32_t& offset, std::uint32_t& size)
    {
        offset = psx::kSectorSize;
        size = 3;
        return true;
    };
    return !mount() && disc->ReadSector(file->lba + 1U, after.data()) && before == after;
}

bool CheckBatch(psx::IDiscSource& disc, std::span<const runtime::AssetReplacement> entries)
{
    const auto data = disc.ReadFile("BIN/BATCH");
    return data && std::ranges::all_of(
                       entries,
                       [&](const auto& entry)
                       {
                           const auto offset = (entry.entry + 1U) * psx::kSectorSize;
                           return offset < data->size() && (*data)[offset] == entry.bytes.front();
                       });
}

bool BatchAssets()
{
    auto game = AssetGame();
    game.resolve_asset = [](std::string_view, std::size_t entry, std::span<const std::uint8_t>,
                            std::uint32_t& offset, std::uint32_t& size)
    {
        offset = static_cast<std::uint32_t>(entry + 1U) * psx::kSectorSize;
        size = 1;
        return true;
    };
    std::vector<runtime::AssetReplacement> entries;
    constexpr std::size_t kBatchCount = 65;
    if (!runtime::ReadAssets("batch.pk4", entries) || entries.size() != kBatchCount)
    {
        return false;
    }
    std::string first;
    for (int pass = 0; pass < 2; ++pass)
    {
        auto disc = psx::OpenExtractedTree("batch", "BOOT");
        std::string fingerprint;
        std::string error;
        if (!runtime::MountAssets(game, disc, entries, fingerprint, error) || fingerprint.empty() ||
            (pass != 0 && first != fingerprint))
        {
            return false;
        }
        first = fingerprint;
        if (!CheckBatch(*disc, entries))
        {
            return false;
        }
        std::ranges::reverse(entries);
    }
    return true;
}

bool Assets()
{
    const auto options = Parse({"game", "--asset-pack", "assets.pk4"});
    auto disc = psx::OpenExtractedTree("disc", "BOOT");
    std::vector<runtime::AssetReplacement> entries;
    if (!disc || !runtime::ReadAssets(options.asset_pack, entries) || entries.size() != 1)
    {
        return false;
    }
    const auto game = AssetGame();
    const auto original = disc->ReadFile("BIN/PAGE");
    if (!original)
    {
        return false;
    }
    std::string hash;
    std::string error;
    const auto mount = [&] { return runtime::MountAssets(game, disc, entries, hash, error); };
    entries.push_back(entries.front());
    if (mount() || !hash.empty() || original != disc->ReadFile("BIN/PAGE"))
    {
        return false;
    }
    entries.pop_back();
    auto& asset = entries.front();
    const auto digest = asset.sha256;
    asset.sha256 = "wrong";
    if (mount())
    {
        return false;
    }
    asset.sha256 = digest;
    asset.bytes.pop_back();
    if (mount())
    {
        return false;
    }
    asset.bytes.push_back('z');
    if (!mount() || hash.empty())
    {
        return false;
    }
    constexpr std::array<std::uint32_t, 3> kSlots{10, 20, 30};
    disc->BindSlotLbas(kSlots);
    const auto patched = disc->ReadFile("BIN/PAGE");
    auto expected = *original;
    expected.resize(psx::kSectorSize);
    expected.insert(expected.end(), {'x', 'y', 'z', '!'});
    return patched == expected && BatchAssets() && VirtualReads();
}

bool Rejections()
{
    for (const auto* pack : {"clash.pk4", "escape.pk4", "missing.pk4", "profile.toml"})
    {
        if (Parse({"game", "--pack", pack}).parse_error.empty())
        {
            return false;
        }
    }
    for (const auto* path : {
             "pack:../profile.toml",
             "pack:/profile.toml",
             "pack:C:/profile.toml",
             "pack:nul.toml",
             "pack:large.toml",
             "pack:missing",
             "pack:",
         })
    {
        if (Parse({"game", "--pack", "base.pk4", "--config", path}).parse_error.empty())
        {
            return false;
        }
    }
    const auto bomb = Parse({"game", "--pack", "bomb.pk4", "--config", "pack:profile.toml"});
    const auto bad = Parse(
        {"game", "--pack", "base.pk4", "--pack", "damaged.pk4", "--config", "pack:profile.toml"});
    const auto vanilla =
        Parse({"game", "--vanilla", "--pack", "missing.pk4", "--config", "pack:profile.toml"});
    return !bomb.parse_error.empty() && !bad.parse_error.empty() && vanilla.parse_error.empty() &&
           !vanilla.packed_config &&
           !Parse({"game", "--config", "pack:profile.toml"}).parse_error.empty();
}

}

namespace
{
int RunTest(int /*argc*/, char** /*argv*/)
{
    modding::RegisterPackLoader();
#ifdef ENGINE_TEXTURE_PACK
    psx::SetPrimitiveOwner(nullptr,
                           {.sprite_key = [](const void*, bool*) -> std::uint64_t { return 1U; }});
    const bool textures = MotionLayers() && TextureLayers() && CompanionPbrAndRenderTOML();
    psx::SetPrimitiveOwner(nullptr);
    if (!textures)
    {
        std::fputs("PK4 texture or motion ownership failed\n", stderr);
        return 1;
    }
#endif
    if (!Profiles() || !Rejections() || !Assets())
    {
        std::fputs("PK4 settings or validation failed\n", stderr);
        return 1;
    }
    return 0;
}

const test_suite::Entry kEntry{"packs_test", RunTest};

} // namespace
