#include "../suite.h"
#include "compat/psx/cdrom/disc.h"
#include "engine/assets/asset_mount.h"
#include "engine/assets/asset_source.h"
#include "engine/assets/pack_archive.h"
#ifdef ENGINE_TEXTURE_PACK
  #include "../test_util.h"
  #include "compat/psx/gpu/video.h"
  #include "engine/core/jobs/task_pool.h"
  #include "engine/media/spell_recipe.h"
  #include "engine/media/sprite_extensions.h"
  #include "engine/media/textures.h"
  #include "engine/platform/video/render_overrides.h"
  #include "engine/platform/video/texture_source.h"
#endif
#include "engine/modding/mod_manager.h"
#include "engine/settings/options.h"
#include "sdk/runtime/game.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <thread>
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
    const Paths mixed{"mixed.zip"};
    auto audio = Parse({"game", "--pack", "audio.zip"});
    auto source = runtime::CreateTextureSource(audio, false);
    if (!audio.pack_files || audio.pack_files->Archives().front().use_count() != 1 ||
        source->HasItemIcons() || !ResolveTexture(*source, 0U))
    {
        return false;
    }

    auto base = Parse({"game", "--pack", "motion.zip", "--pack", "audio.zip"});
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
    if (!source->SetModPacks(Paths{"changed.zip"}) || source->HasItemIcons() ||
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
    auto explicit_pack = Parse({"game", "--pack", "mixed.zip"});
    auto source = runtime::CreateTextureSource(explicit_pack, false);
    if (!explicit_pack.pack_files ||
        explicit_pack.pack_files->Archives().front().use_count() != 2 ||
        source->SpriteOffsetFor(nullptr).x != 7 || !ResolveTexture(*source, kMixed, true))
    {
        return false;
    }
    explicit_pack = {};
    for (const auto* path : {"directory.zip", "blocked.zip"})
    {
        if (!source->SetModPacks(Paths{path}) || !ResolveTexture(*source, 0U))
        {
            return false;
        }
    }
    return source->SetModPacks(Paths{"raw.zip"}) && ResolveTexture(*source, 0xFF070605U) &&
           source->SetModPacks(Paths{"large_mod.zip"}) && ResolveTexture(*source, 0xFF070809U) &&
           source->SetModPacks({}) && source->SpriteOffsetFor(nullptr).x == 7 &&
           ResolveTexture(*source, kMixed, true);
}

bool CompanionPbrAndRenderTOML()
{
    using Paths = std::array<std::filesystem::path, 1>;
    runtime::Options capture{};
    capture.texture_dump = "texture-captures";
    std::filesystem::create_directories(capture.texture_dump);
    auto mod_only = runtime::CreateTextureSource(capture, false, Paths{"companion.zip"});
    constexpr std::array<std::uint32_t, 1> kOriginal{0xFF030201U};
    std::array<std::uint32_t, 16> output{};
    std::vector<std::uint32_t> normals;
    std::vector<std::uint32_t> orm;
    bool authored = false;
    bool has_normal = false;
    bool has_orm = false;
    bool companion_only = false;
    const platform::gfx::TextureSourceInfo channels{.authored_brightmap = &authored,
                                                    .raw_vram_hash = 0xDEADBEEFULL,
                                                    .normal_rgba = &normals,
                                                    .orm_rgba = &orm,
                                                    .has_normal = &has_normal,
                                                    .has_orm = &has_orm,
                                                    .companion_only = &companion_only};
    const auto resolve = [&]() { return mod_only->Resolve(1, 1, channels, kOriginal, output); };
    const bool found = resolve();
    const auto atmo = platform::gfx::GetEffectiveRenderAtmosphere();
    const auto spell = platform::gfx::ResolveRenderSpellRule(0x16DU);
    const auto mat =
        platform::gfx::ResolveRenderMaterialForClass(platform::gfx::MaterialSurfaceClass::Ground);
    const bool ok =
        found && companion_only && authored && has_normal && has_orm && normals.size() == 16U &&
        orm.size() == 16U && (normals.front() & 0x00FFFFFFU) == 0x00FF8080U &&
        atmo.fog_density.has_value() && *atmo.fog_density > 0.2F && spell.has_value() &&
        spell->suppress.has_value() && !*spell->suppress && mat.active && mat.roughness < 0.5F;
    // A changed stack must drop the previous defaults and any now absent channels.
    const std::array<std::filesystem::path, 3> layers{"normal.zip", "metal.zip", "alias.zip"};
    const bool layered = mod_only->SetModPacks(layers) && resolve() && companion_only && authored &&
                         has_normal && has_orm && (output[0] >> 24U) == 189U &&
                         (normals.front() & 255U) == 95U && (orm.front() & 255U) == 17U &&
                         !platform::gfx::GetEffectiveRenderAtmosphere().fog_density;
    const bool partial = mod_only->SetModPacks(Paths{"metal.zip"}) && resolve() && companion_only &&
                         !authored && !has_normal && has_orm && output.front() == kOriginal.front();
    const bool alias_only = mod_only->SetModPacks(Paths{"alias.zip"}) && resolve() &&
                            companion_only && authored && !has_normal && !has_orm &&
                            (output.front() >> 24U) == 189U;
    const bool cleared = mod_only->SetModPacks({}) && !resolve() && !companion_only && !authored &&
                         !has_normal && !has_orm;
    return ok && layered && partial && alias_only && cleared;
}

bool IndexedRelief(platform::gfx::ITextureSource& source)
{
    constexpr std::array<std::uint32_t, 1> kOriginal{0xFF030204U};
    std::array<std::uint32_t, 16> palette{};
    std::array<std::uint32_t, 16> output{};
    std::vector<std::uint32_t> normals;
    bool has_normal = false;
    const platform::gfx::TextureSourceInfo info{.normal_rgba = &normals,
                                                .has_normal = &has_normal,
                                                .palette = palette,
                                                .area = 26,
                                                .surface = "ground"};
    for (const auto tint : {0xFF554433U, 0xFF776655U})
    {
        palette[2] = tint;
        if (!source.Resolve(1, 1, info, kOriginal, output) || output.back() != tint ||
            !has_normal || normals.size() != output.size() || (normals.front() >> 24U) != 0U ||
            (normals.back() >> 24U) != 255U || (normals.front() & 255U) >= 128U)
        {
            return false;
        }
    }
    const auto lookup = [&](std::uint16_t area, std::uint8_t slot)
    {
        const std::array indices{slot};
        const platform::gfx::TextureSourceInfo indexed{
            .indices = indices, .area = area, .surface = "ground"};
        return source.Resolve(1, 1, indexed, kOriginal, output) ? output.back() : 0U;
    };
    return lookup(27, 15) == 0xFF070605U && lookup(27, 16) == 0U && lookup(28, 255) == 0xFF0A0908U;
}

struct GroundSample
{
    std::uint32_t color{};
    std::uint32_t normal_x{};
    std::uint32_t occlusion{};
    bool emissive{};
    bool companion{};

    bool operator==(const GroundSample&) const = default;

    bool Matches(const char* binding, const GroundSample& expected) const
    {
        if (*this == expected)
        {
            return true;
        }
        std::fprintf(stderr,
                     "%s got color=%08x normal=%u occlusion=%u emissive=%d companion=%d, "
                     "expected %08x %u %u %d %d\n",
                     binding, color, normal_x, occlusion, emissive, companion, expected.color,
                     expected.normal_x, expected.occlusion, expected.emissive, expected.companion);
        return false;
    }
};

constexpr std::uint32_t kPaintedPixel = 0xFF030201U;
constexpr std::uint32_t kRecoloredPixel = 0xFF030204U;

GroundSample SampleGround(platform::gfx::ITextureSource& source, std::uint32_t pixel,
                          std::uint64_t raw = 0xDEADBEEFULL,
                          platform::gfx::PendingTextureUpdate* pending = nullptr)
{
    GroundSample result;
    std::array<std::uint32_t, 16> output{};
    std::vector<std::uint32_t> normals;
    std::vector<std::uint32_t> orm;
    bool has_normal = false;
    bool has_orm = false;
    const platform::gfx::TextureSourceInfo info{.authored_brightmap = &result.emissive,
                                                .raw_vram_hash = raw,
                                                .normal_rgba = &normals,
                                                .orm_rgba = &orm,
                                                .has_normal = &has_normal,
                                                .has_orm = &has_orm,
                                                .companion_only = &result.companion,
                                                .pending = pending,
                                                .area = 24,
                                                .surface = "ground"};
    if (!source.Resolve(1, 1, info, std::array{pixel}, output) ||
        (has_normal && normals.size() != output.size()) || (has_orm && orm.size() != output.size()))
    {
        return {};
    }
    result.color = output.front();
    result.normal_x = has_normal ? normals.front() & 255U : 0U;
    result.occlusion = has_orm ? orm.front() & 255U : 0U;
    return result;
}

bool TerrainDefaults(platform::gfx::ITextureSource& source)
{
    // One painted color, the same raw texel after a palette swap, then only the area binding.
    return source.Features().scoped && source.Features().indexed && IndexedRelief(source) &&
           SampleGround(source, kPaintedPixel).Matches("Painted", {0xBD030221U, 95, 38, true}) &&
           SampleGround(source, kRecoloredPixel).Matches("Raw", {0xBD030216U, 95, 38, true}) &&
           SampleGround(source, kRecoloredPixel, 0).Matches("Area", {0xFF03020BU}) &&
           platform::gfx::ResolveAtmosphereForArea(24).fog_density == 0.375F;
}

bool TerrainDetail(platform::gfx::ITextureSource& source, std::uint32_t duration)
{
    // The upper layer clears albedo and emission. Its painted and the lower raw normal
    // both use shared.png, so a path-only decode key would return the same value twice.
    const auto cast = source.Spell(91, 381);
    const auto fallback = source.Spell(92, 381);
    return SampleGround(source, kPaintedPixel)
               .Matches("Layered painted", {kPaintedPixel, 144, 17, false, true}) &&
           SampleGround(source, kRecoloredPixel)
               .Matches("Layered raw", {kRecoloredPixel, 95, 17, false, true}) &&
           platform::gfx::ResolveAtmosphereForArea(24).fog_density == 0.5F &&
           platform::gfx::ResolveAtmosphereForArea(25).fog_density == 0.125F && cast &&
           cast->duration_ms == duration && cast->phases.size() == 1U &&
           cast->phases.front().params.duration_ms == 40U &&
           cast->phases.front().params.camera_trauma == 0.25F && fallback &&
           fallback->duration_ms == 60U && !source.Spell(92, 382);
}

bool AsyncTerrainLayers(std::span<const std::filesystem::path> paths)
{
    auto source = runtime::CreateTextureSource({}, true, paths);
    platform::gfx::PendingTextureUpdate painted;
    platform::gfx::PendingTextureUpdate raw;
    constexpr auto kTile = 0xDEADBEEFULL;
    (void)SampleGround(*source, kPaintedPixel, kTile, &painted);
    (void)SampleGround(*source, kRecoloredPixel, kTile, &raw);
    core::jobs::DrainSharedTaskPool();
    return painted && raw && source->ConsumePausedReplay() && !source->ConsumePausedReplay() &&
           TerrainDetail(*source, 80) &&
           SampleGround(*source, kRecoloredPixel, kTile, &raw).normal_x == 95 && !raw;
}

bool PresentationLayers()
{
    const std::array<std::filesystem::path, 3> paths{"terrain.zip", "detail.zip", "live"};
    if (!AsyncTerrainLayers(std::span(paths).first(2)))
    {
        std::fputs("Presentation decode publication failed\n", stderr);
        return false;
    }
    runtime::Options options;
    options.headless = true;
    options.offscreen = true;
    auto source = runtime::CreateTextureSource(options, true);
    if (!source->SetModPacks(std::span(paths).first(1)) || !TerrainDefaults(*source))
    {
        std::fputs("Presentation material fallback failed\n", stderr);
        return false;
    }
    const auto live = paths.back() / "assets/spells/ability_091.vfx.toml";
    if (!test_util::WriteText(live, "schema = 1\nduration_ms = 100\n") ||
        !source->SetModPacks(paths) || !TerrainDetail(*source, 100))
    {
        std::fputs("Presentation layer merge failed\n", stderr);
        return false;
    }
    const auto cast = source->Spell(91, 381);
    // Shrinking below the inherited phase end must preserve the whole live generation.
    if (!test_util::WriteText(live, "schema = 1\nduration_ms = 10\n") || source->Reload() ||
        source->Spell(91, 381) != cast || !TerrainDetail(*source, 100))
    {
        std::fputs("Invalid presentation reload changed the active layers\n", stderr);
        return false;
    }
    return test_util::WriteText(live, "schema = 1\nduration_ms = 120\n") && source->Reload() &&
           TerrainDetail(*source, 120) && cast->duration_ms == 100U && source->SetModPacks({}) &&
           !source->Spell(91, 381) && !source->NeedsCellTextures() &&
           !platform::gfx::ResolveAtmosphereForArea(24).fog_density;
}
#endif

bool Profiles()
{
    const auto options = Parse(
        {"game", "--config", "pack:profile.toml", "--pack", "base.zip", "--pack=override.zip"});
    if (!options.parse_error.empty() || !options.pack_files ||
        !runtime::ResolveConfigPath(options, "user", "settings").empty())
    {
        return false;
    }
    const auto legacy_options =
        Parse({"game", "--config", "pack:profile.toml", "--pack", "legacy.pk4"});
    if (!legacy_options.parse_error.empty() || !legacy_options.pack_files ||
        !legacy_options.packed_config)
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

bool PackSetVfsParity()
{
    const auto options = Parse({"game", "--pack", "base.zip", "--pack", "override.zip"});
    if (!options.parse_error.empty() || !options.pack_files)
    {
        return false;
    }
    const runtime::PackSet& files = *options.pack_files;
    runtime::AssetSource vfs;
    std::string error;
    if (!vfs.MountPackSet(options.pack_files, runtime::MountPriority::Prepend, &error) ||
        vfs.MountCount() != 2U)
    {
        return false;
    }

    // Later pack (override.pk4) wins over base.pk4, with case-insensitive lookup.
    const auto expected_profile = files.ReadAll("profile.toml", 4096U);
    const auto vfs_profile = vfs.ReadAll("PROFILE.TOML", 4096U);
    if (!expected_profile || !vfs_profile || expected_profile->size() != vfs_profile->size())
    {
        return false;
    }
    const std::string_view profile_text(reinterpret_cast<const char*>(vfs_profile->data()),
                                        vfs_profile->size());
    if (!profile_text.contains("width = 800") ||
        vfs.FileSize("profile.toml") != files.FileSize("profile.toml"))
    {
        return false;
    }

    // Hit, miss, directory, ReadAt, bounded read, and Enumerate parity.
    if (!vfs.Exists("DATA\\FILE.EMI;1") || vfs.Exists("missing/nope.bin") ||
        vfs.FileSize("missing/nope.bin").has_value() || vfs.Exists("data") ||
        vfs.FileSize("data").has_value() || vfs.ReadAll("data/file.emi", 2U).has_value())
    {
        return false;
    }
    std::array<std::uint8_t, 2> slice{};
    const auto got = vfs.ReadAt("DATA\\FILE.EMI;1", 1U, slice);
    if (!got || *got != 2U || slice[0] != 1U || slice[1] != 0xFFU)
    {
        return false;
    }
    const auto root = vfs.Enumerate();
    const auto data_dir = vfs.Enumerate("DATA");
    if (root != files.Enumerate() || data_dir != std::vector<std::string>{"file.emi"} ||
        data_dir != files.Enumerate("data"))
    {
        return false;
    }

    // Precedence against lower-priority (Append) and higher-priority (Prepend) loose dirs.
    const std::filesystem::path low_dir = "vfs_low_dir";
    const std::filesystem::path high_dir = "vfs_high_dir";
    std::filesystem::create_directories(low_dir);
    std::filesystem::create_directories(high_dir);
    {
        std::ofstream(low_dir / "profile.toml") << "low";
        std::ofstream(low_dir / "only_low.txt") << "hello";
        std::ofstream(high_dir / "profile.toml") << "high";
    }
    const bool low_ok = vfs.Mount(low_dir, runtime::MountPriority::Append);
    const auto after_low = vfs.ReadAll("profile.toml", 4096U);
    const auto only_low = vfs.ReadAll("only_low.txt", 4096U);
    const bool high_ok = vfs.Mount(high_dir, runtime::MountPriority::Prepend);
    const auto after_high = vfs.ReadAll("profile.toml", 4096U);
    std::filesystem::remove_all(low_dir);
    std::filesystem::remove_all(high_dir);
    if (!low_ok || !high_ok || !after_low || !only_low || !after_high ||
        std::string_view(reinterpret_cast<const char*>(after_low->data()), after_low->size()) !=
            profile_text ||
        std::string_view(reinterpret_cast<const char*>(only_low->data()), only_low->size()) !=
            "hello" ||
        std::string_view(reinterpret_cast<const char*>(after_high->data()), after_high->size()) !=
            "high")
    {
        return false;
    }

    // File-over-directory shadowing across 3 packs (later dir does not revive earlier hidden file).
    const auto shadow =
        Parse({"game", "--pack", "directory.zip", "--pack", "blocked.zip", "--pack", "raw.zip"});
    if (!shadow.pack_files)
    {
        return false;
    }
    // Compute exact nested entry path from directory.pk4 instead of hardcoding hash.
    const auto first_entries = shadow.pack_files->Archives().front()->Files();
    if (first_entries.empty())
    {
        return false;
    }
    const std::string_view nested_path = first_entries.front();
    runtime::AssetSource shadow_vfs;
    if (!shadow_vfs.MountPackSet(shadow.pack_files, runtime::MountPriority::Prepend))
    {
        return false;
    }
    return shadow.pack_files->Find(nested_path) == runtime::PackEntry::Hidden &&
           shadow.pack_files->Resolve(nested_path) == nullptr &&
           shadow.pack_files->Find("media/render") == runtime::PackEntry::Directory &&
           shadow_vfs.Exists("media/render") == false && !shadow_vfs.Exists(nested_path) &&
           shadow_vfs.Enumerate("media/render").size() == 1U;
}

bool PackSetEdgeCasesAndConcurrency()
{
    // Empty archive and empty PackSet behavior.
    const auto empty_opts = Parse({"game", "--pack", "empty.zip"});
    if (!empty_opts.parse_error.empty() || !empty_opts.pack_files)
    {
        return false;
    }
    runtime::AssetSource empty_vfs;
    if (!empty_vfs.MountPackSet(empty_opts.pack_files, runtime::MountPriority::Prepend) ||
        empty_vfs.MountCount() != 1U || empty_vfs.Exists("profile.toml") ||
        !empty_vfs.Enumerate().empty() ||
        empty_opts.pack_files->Find("x") != runtime::PackEntry::Missing)
    {
        return false;
    }
    // Empty PackSet rejected cleanly without changing MountCount.
    const auto null_set = std::make_shared<runtime::PackSet>();
    if (empty_vfs.MountPackSet(null_set) || empty_vfs.MountCount() != 1U)
    {
        return false;
    }

    // max_mounts enforcement across PackSet + Mount.
    const auto two_packs = Parse({"game", "--pack", "base.zip", "--pack", "override.zip"});
    if (!two_packs.pack_files)
    {
        return false;
    }
    const auto loose = Parse({"game", "--pack", "loose", "--config", "pack:ASSETS/entries.toml"});
    if (!loose.packed_config || !loose.packed_config->contains("BIN/PAGE"))
    {
        return false;
    }
    runtime::AssetSource unbounded;
    for (std::size_t i = 0; i < 513U; ++i)
    {
        if (!unbounded.MountPackSet(two_packs.pack_files, runtime::MountPriority::Append))
        {
            return false;
        }
    }
    if (unbounded.MountCount() != 1026U || !unbounded.Exists("profile.toml"))
    {
        return false;
    }
    runtime::AssetSource tight_vfs(runtime::AssetLimits{.max_mounts = 1U});
    if (tight_vfs.MountPackSet(two_packs.pack_files) || tight_vfs.MountCount() != 0U)
    {
        return false;
    }
    runtime::AssetSource exact_vfs(runtime::AssetLimits{.max_mounts = 2U});
    if (!exact_vfs.MountPackSet(two_packs.pack_files) || exact_vfs.MountCount() != 2U ||
        exact_vfs.Mount("empty.zip", runtime::MountPriority::Append))
    {
        return false;
    }

    // Leading, trailing, double slashes and traversal rejection.
    for (const std::string_view bad : {"/profile.toml", "profile.toml/", "data//file.emi",
                                       "data/../profile.toml", "data/./file.emi", "../base.zip"})
    {
        if (two_packs.pack_files->Find(bad) != runtime::PackEntry::Missing ||
            two_packs.pack_files->Resolve(bad) != nullptr ||
            !two_packs.pack_files->Enumerate(bad).empty() || exact_vfs.Exists(bad) ||
            exact_vfs.FileSize(bad).has_value() || exact_vfs.ReadAll(bad).has_value() ||
            !exact_vfs.Enumerate(bad).empty())
        {
            return false;
        }
    }

    // Concurrent Find/Resolve/Read/Enumerate racing on initial lazy index build.
    auto fresh_set = std::make_shared<runtime::PackSet>();
    fresh_set->Add(runtime::PackArchive::Open("base.zip"));
    fresh_set->Add(runtime::PackArchive::Open("override.zip"));
    std::atomic<bool> start{false};
    std::atomic<bool> ok{true};
    constexpr std::size_t kThreads = 8U;
    std::vector<std::thread> workers;
    workers.reserve(kThreads);
    for (std::size_t t = 0U; t < kThreads; ++t)
    {
        workers.emplace_back(
            [&]
            {
                while (!start.load(std::memory_order_acquire))
                {
                    std::this_thread::yield();
                }
                for (int i = 0; i < 200; ++i)
                {
                    const bool valid =
                        fresh_set->Find("PROFILE.TOML") == runtime::PackEntry::File &&
                        fresh_set->Find("missing/file.bin") == runtime::PackEntry::Missing &&
                        fresh_set->Resolve("data/file.emi") != nullptr &&
                        fresh_set->FileSize("data/file.emi") == 3U &&
                        fresh_set->Enumerate("data") == std::vector<std::string>{"file.emi"};
                    if (!valid)
                    {
                        ok.store(false, std::memory_order_relaxed);
                    }
                }
            });
    }
    start.store(true, std::memory_order_release);
    for (auto& w : workers)
    {
        w.join();
    }
    return ok.load(std::memory_order_relaxed);
}

runtime::Game AssetGame()
{
    runtime::Game game;
    game.resolve_asset = [](const char* path, std::size_t path_len, std::size_t entry,
                            const std::uint8_t*, std::size_t, std::uint32_t* offset,
                            std::uint32_t* size) noexcept
    {
        *offset = psx::kSectorSize;
        constexpr std::uint32_t kPayloadSize = 3;
        *size = kPayloadSize;
        return path != nullptr && std::string_view(path, path_len) == "BIN/PAGE" && entry == 1;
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
    game.resolve_asset = [](const char*, std::size_t, std::size_t, const std::uint8_t*, std::size_t,
                            std::uint32_t* offset, std::uint32_t* size) noexcept
    {
        *offset = psx::kSectorSize;
        *size = 3;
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
    game.resolve_asset = [](const char*, std::size_t, std::size_t entry, const std::uint8_t*,
                            std::size_t, std::uint32_t* offset, std::uint32_t* size) noexcept
    {
        *offset = static_cast<std::uint32_t>(entry + 1U) * psx::kSectorSize;
        *size = 1;
        return true;
    };
    std::vector<runtime::AssetReplacement> entries;
    constexpr std::size_t kBatchCount = 4097;
    if (!runtime::ReadAssets("batch.zip", entries) || entries.size() != kBatchCount)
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
    const auto options = Parse({"game", "--asset-pack", "assets.zip"});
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

bool SpriteComposition()
{
    using enum psx::SpriteLayer;
    constexpr psx::SpriteCell dial{.u = 32, .v = 56, .w = 24, .h = 16};
    constexpr psx::SpriteCell pin{.u = 64, .w = 8, .h = 8};
    constexpr std::array<std::uint8_t, 5> cells{6, 0, 0, 32, 56};
    psx::SpriteState state{.area = 7,
                           .section = 2,
                           .pose = 19,
                           .encounter = 12,
                           .action = 4,
                           .actor_state = 3,
                           .active = true,
                           .cells = cells};
    auto source = runtime::CreateTextureSource(Parse({"game", "--pack", "incomplete.zip"}), false);
    if (source->ComposeSprite(state, pin).suppress ||
        !source->SetModPacks(std::array{std::filesystem::path{"clock.zip"}}))
    {
        return false;
    }
    const auto plan = source->ComposeSprite(state, dial);
    if (!plan.suppress || plan.tiles.size() != 3 || plan.tiles[0].layer != Behind ||
        plan.tiles[1].layer != Replace || plan.tiles[2].layer != Overlay)
    {
        return false;
    }
    const auto& strap = plan.tiles.front();
    if (!strap.indexed || psx::SpriteAnchor(dial.w, strap.rel_x, strap.w, false) != -3 ||
        psx::SpriteAnchor(dial.w, strap.rel_x, strap.w, true) != 25 ||
        psx::SpriteAnchor(dial.h, strap.rel_y, strap.h, true) != 9)
    {
        return false;
    }
    const auto hidden = source->ComposeSprite(state, pin);
    if (!hidden.suppress || !hidden.tiles.empty())
    {
        return false;
    }
    const auto first = plan.tiles.back().id;
    for (const auto step : std::array<std::uint8_t, 6>{0, 1, 2, 2, 3, 4})
    {
        state.step_tick = step;
        ++state.tick;
        const auto frame = source->ComposeSprite(state, dial);
        if (frame.tiles.size() != 3 || frame.tiles.back().id != first + (step / 2) % 2)
        {
            return false;
        }
    }
    const auto next = source->DecodeSpriteExtension(first + 1U, true);
    if (!next || next->rgba.front() != 0xff000002U)
    {
        return false;
    }
    state.pose = 20;
    state.action = 5;
    state.cells = {};
    const auto changed = source->ComposeSprite(state, dial);
    if (changed.suppress || changed.tiles.size() != 1 || source->ComposeSprite(state, pin).suppress)
    {
        return false;
    }
    state.area = 8;
    if (!source->ComposeSprite(state, dial).tiles.empty())
    {
        return false;
    }
    state.area = 7;
    auto vanilla =
        runtime::CreateTextureSource(Parse({"game", "--vanilla", "--pack", "clock.zip"}), false);
    if (vanilla->SetModPacks(std::array{std::filesystem::path{"clock.zip"}}))
    {
        return false;
    }
    const auto untouched = vanilla->ComposeSprite(state, dial);
    return !untouched.suppress && untouched.tiles.empty() &&
           !runtime::ParseSpriteExtensionsJson(
               R"({"schema":2,"areas":[7],"rules":[{"op":"attach","id":"bad","parent_joint":{"u":0,"v":0,"size":0},"file_1x":"../bad.png","w":1,"h":1}]})") &&
           !runtime::ParseSpriteExtensionsJson(
               R"({"schema":2,"areas":[7],"rules":[{"op":"suppress","id":"bad","parent_joint":{"u":0,"v":0,"size":0},"when":{"pose":-1}}]})");
}

bool SpriteExtensions()
{
    // Schema validation and path traversal rejection.
    if (runtime::ParseSpriteExtensionsJson(R"({"schema":2,"areas":[120],"tiles":[]})") ||
        runtime::ParseSpriteExtensionsJson(
            R"({"schema":1,"areas":[120],"tiles":[{"id":"bad","parent_joint":{"u":0,"v":0,"size":0},"rel_x":0,"rel_y":0,"w":2,"h":2,"file_1x":"../evil.png","file_4x":"ok.png"}]})") ||
        runtime::ParseSpriteExtensionsJson(
            R"({"schema":1,"areas":[],"tiles":[{"id":"x","parent_joint":{"u":0,"v":0,"size":0},"rel_x":0,"rel_y":0,"w":2,"h":2,"file_1x":"a.png","file_4x":"b.png"}]})"))
    {
        return false;
    }

    auto empty = Parse({"game", "--pack", "empty.zip"});
    auto source = runtime::CreateTextureSource(empty, false);
    const std::array<std::uint8_t, 15> open_pose{{
        7,
        10,
        20,
        160,
        0, // origin (kSpar) at (10, 20)
        1,
        12,
        23,
        64,
        16, // open_front joint at (12, 23) -> delta (+2, +3)
        11,
        8,
        19,
        168,
        64, // back joint at (8, 19) -> delta (-2, -1)
    }};
    const std::array<std::uint8_t, 15> bent_pose{{
        7,
        10,
        20,
        160,
        0, // origin (kSpar) at (10, 20)
        10,
        15,
        22,
        40,
        0, // bent_front joint at (15, 22) -> delta (+5, +2)
        11,
        8,
        19,
        168,
        64, // back joint at (8, 19) -> delta (-2, -1)
    }};
    const std::array<std::uint8_t, 20> suppressed_back_pose{{
        7,  10, 20, 160, 0,  1, 12, 23, 64, 16,
        11, 8,  19, 168, 64, 3, 0,  0,  0,  80, // unless_present for open_back/bent_back
    }};
    std::array<psx::SpriteExtensionTile, psx::kMaxSpriteExtensions> matched{};
    std::uint8_t covered = 0xFFU;
    if (source->MatchSpriteExtensions(120, open_pose, 0, matched, &covered) != 0U || covered != 0U)
    {
        return false;
    }

    const std::array<std::filesystem::path, 1> ext_pack{"sprite_ext.zip"};
    if (!source->SetModPacks(ext_pack) || source->SpriteExtensionRevision() == 0U)
    {
        return false;
    }
    // Non-matching area returns 0.
    if (source->MatchSpriteExtensions(99, open_pose, 0, matched, &covered) != 0U || covered != 0U)
    {
        return false;
    }
    // Open pose: open_front confirms stance "open", selecting open_back (no double-draw).
    if (source->MatchSpriteExtensions(120, open_pose, 0, matched, &covered) != 2U || covered != 3U)
    {
        return false;
    }
    if (matched[0].indexed || !matched[1].indexed || matched[0].rel_x != -8 ||
        matched[0].rel_y != -2 || matched[0].side != 1U || matched[1].rel_x != -6 ||
        matched[1].rel_y != -7 || matched[1].side != 2U)
    {
        return false;
    }
    // Verify 4x vs 1x decoding and RGB zeroing on transparent pixels.
    const auto hi = source->DecodeSpriteExtension(matched[0].id, true);
    const auto lo = source->DecodeSpriteExtension(matched[0].id, false);
    if (!hi || hi->scale != 4 || hi->width != 8 || hi->height != 8 || hi->rgba[0] != 0xFFFF8000U ||
        !lo || lo->scale != 1 || lo->width != 2 || lo->height != 2 || lo->rgba[0] != 0xFF0000FFU ||
        lo->rgba[1] != 0U)
    {
        return false;
    }
    // Bent pose: bent_front confirms stance "bent", selecting bent_back (rel_x=-9, rel_y=-7).
    if (source->MatchSpriteExtensions(165, bent_pose, 0, matched, &covered) != 2U || covered != 3U)
    {
        return false;
    }
    const auto& bent_front = matched[0].side == 1U ? matched[0] : matched[1];
    const auto& bent_back = matched[0].side == 2U ? matched[0] : matched[1];
    if (bent_front.rel_x != -3 || bent_front.rel_y != -1 || bent_back.rel_x != -11 ||
        bent_back.rel_y != -8)
    {
        return false;
    }
    // Missing file_4x falls back cleanly to file_1x.
    const auto fallback = source->DecodeSpriteExtension(bent_back.id, true);
    if (!fallback || fallback->scale != 1 || fallback->width != 2 || fallback->height != 2)
    {
        return false;
    }
    // unless_present suppresses the back wing tile cleanly.
    if (source->MatchSpriteExtensions(120, suppressed_back_pose, 0, matched, &covered) != 1U ||
        covered != 1U)
    {
        return false;
    }
    // Unmounting clears extensions cleanly.
    if (!source->SetModPacks({}) ||
        source->MatchSpriteExtensions(120, open_pose, 0, matched, &covered) != 0U || covered != 0U)
    {
        return false;
    }
    return true;
}

bool Rejections()
{
    for (const auto* pack : {"clash.zip", "escape.zip", "missing.zip", "profile.toml"})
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
             "pack:missing",
             "pack:",
         })
    {
        if (Parse({"game", "--pack", "base.zip", "--config", path}).parse_error.empty())
        {
            return false;
        }
    }
    const auto large = Parse({"game", "--pack", "base.zip", "--config", "pack:large.toml"});
    const auto bomb = Parse({"game", "--pack", "bomb.zip", "--config", "pack:profile.toml"});
    const auto bad = Parse(
        {"game", "--pack", "base.zip", "--pack", "damaged.zip", "--config", "pack:profile.toml"});
    const auto vanilla =
        Parse({"game", "--vanilla", "--pack", "missing.zip", "--config", "pack:profile.toml"});
    return large.packed_config && large.packed_config->size() == 1024UZ * 1024 + 1U &&
           !bomb.parse_error.empty() && !bad.parse_error.empty() && vanilla.parse_error.empty() &&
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
    const auto check = [](const char* name, bool passed)
    {
        if (!passed)
        {
            std::fprintf(stderr, "Pack test failed in %s\n", name);
        }
        return passed;
    };
    const bool textures = check("motion", MotionLayers()) && check("textures", TextureLayers()) &&
                          check("companions", CompanionPbrAndRenderTOML()) &&
                          check("presentation", PresentationLayers()) &&
                          check("extensions", SpriteExtensions()) &&
                          check("composition", SpriteComposition());
    psx::SetPrimitiveOwner(nullptr);
    if (!textures)
    {
        return 1;
    }
#endif
    if (!Profiles() || !PackSetVfsParity() || !PackSetEdgeCasesAndConcurrency() || !Rejections() ||
        !Assets())
    {
        std::fputs("PK4 settings or validation failed\n", stderr);
        return 1;
    }
    return 0;
}

const test_suite::Entry kEntry{"packs_test", RunTest};

} // namespace
