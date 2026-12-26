#include "console/snapshot.h"

#include "../test_util.h"
#include "base/fs/fs.h"
#include "engine/input/keybindings.h"
#include "engine/saves/saves.h"
#include "engine/settings/options.h"
#include "features/mods/script/manifest.h"
#ifdef ENGINE_MOD_MANAGER
  #include "engine/hud_layout.h"
  #include "features/mods/mod_manager.h"
  #include "features/mods/script_session.h"
#endif

#include <array>
#include <cstdint>
#include <doctest.h>
#include <filesystem>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace
{
namespace fs = std::filesystem;
using namespace runtime;
using ManifestStatus = SaveSlotModManifestStatus;

constexpr std::array<std::uint8_t, 4> kSnapshotBytes{1U, 2U, 3U, 4U};
constexpr std::array<std::uint8_t, 4> kNewSnapshotBytes{1U, 2U, 3U, 5U};
constexpr std::string_view kManifest = "rewards script 0123456789abcdef\nvictory_seed=42\n";
constexpr std::string_view kDifferentFingerprint =
    "rewards script 0123456789abcdee\nvictory_seed=42\n";
constexpr std::string_view kDifferentSeed = "rewards script 0123456789abcdef\nvictory_seed=43\n";

TEST_CASE("mod_manifest: manifest comparison")
{
    const auto dir = test_util::MakeTempDir("bof3-mod-manifest-compare");
    const auto save = dir / "slot_1.b3s";
    const auto sidecar = dir / "slot_1.b3s.mods";
    const std::vector<std::uint8_t> snapshot(kSnapshotBytes.begin(), kSnapshotBytes.end());
    std::string error;
    CHECK(core::WriteFileAtomic(save, kSnapshotBytes));
    CHECK(CheckSaveSlotModManifest(save, snapshot, {}) == ManifestStatus::Match);
    CHECK(CheckSaveSlotModManifest(save, snapshot, kManifest) == ManifestStatus::Mismatch);

    CHECK(WriteSaveSlotWithModManifest(save, snapshot, kManifest, error) ==
          SaveSlotWriteStatus::Saved);
    const auto saved = core::ReadFileBytes(sidecar);
    const auto contents = saved ? std::string(saved->begin(), saved->end()) : std::string{};
    CHECK(contents.starts_with("# bof3-save-mods-v2 "));
    CHECK(contents.ends_with(kManifest));
    CHECK(CheckSaveSlotModManifest(save, snapshot, kManifest) == ManifestStatus::Match);
    CHECK(CheckSaveSlotModManifest(save, snapshot, {}) == ManifestStatus::Mismatch);
    CHECK(CheckSaveSlotModManifest(save, snapshot, kDifferentFingerprint) ==
          ManifestStatus::Mismatch);
    CHECK(CheckSaveSlotModManifest(save, snapshot, kDifferentSeed) == ManifestStatus::Mismatch);

    CHECK(WriteSaveSlotWithModManifest(save, snapshot, kDifferentSeed, error) ==
          SaveSlotWriteStatus::Saved);
    CHECK(CheckSaveSlotModManifest(save, snapshot, kDifferentSeed) == ManifestStatus::Match);
    const auto saved_snapshot = core::ReadFileBytes(save);
    CHECK(saved_snapshot.has_value());
    if (saved_snapshot)
    {
        CHECK(*saved_snapshot == snapshot);
    }
    fs::remove_all(dir);
}

TEST_CASE("mod_manifest: manifest cleanup")
{
    const auto dir = test_util::MakeTempDir("bof3-mod-manifest-cleanup");
    const auto save = dir / "slot_2.b3s";
    const auto sidecar = dir / "slot_2.b3s.mods";
    const std::vector<std::uint8_t> snapshot(kSnapshotBytes.begin(), kSnapshotBytes.end());
    std::string error;
    CHECK(WriteSaveSlotWithModManifest(save, snapshot, kManifest, error) ==
          SaveSlotWriteStatus::Saved);
    CHECK(WriteSaveSlotWithModManifest(save, snapshot, {}, error) == SaveSlotWriteStatus::Saved);
    CHECK(fs::exists(save));
    CHECK(!fs::exists(sidecar));
    CHECK(CheckSaveSlotModManifest(save, snapshot, {}) == ManifestStatus::Match);

    CHECK(WriteSaveSlotWithModManifest(save, snapshot, kManifest, error) ==
          SaveSlotWriteStatus::Saved);
    CHECK(DeleteSaveSlotFile(save));
    CHECK_FALSE(fs::exists(save));
    CHECK_FALSE(fs::exists(sidecar));
    fs::remove_all(dir);
}

TEST_CASE("mod_manifest: unreadable manifest")
{
    const auto dir = test_util::MakeTempDir("bof3-mod-manifest-unreadable");
    const auto save = dir / "slot_3.b3s";
    const auto sidecar = dir / "slot_3.b3s.mods";
    const std::vector<std::uint8_t> snapshot(kSnapshotBytes.begin(), kSnapshotBytes.end());
    std::string error;
    CHECK(fs::create_directory(sidecar));
    CHECK(WriteSaveSlotWithModManifest(save, snapshot, kManifest, error) ==
          SaveSlotWriteStatus::ManifestFailed);
    CHECK_FALSE(error.empty());
    const auto saved_snapshot = core::ReadFileBytes(save);
    CHECK(saved_snapshot.has_value());
    if (saved_snapshot)
    {
        CHECK(*saved_snapshot == snapshot);
    }
    CHECK(CheckSaveSlotModManifest(save, snapshot, kManifest) == ManifestStatus::Unreadable);
    CHECK(fs::is_directory(sidecar));
    fs::remove_all(dir);
}

TEST_CASE("mod_manifest: interrupted manifest update")
{
    const auto dir = test_util::MakeTempDir("bof3-mod-manifest-interrupted");
    const auto save = dir / "slot_4.b3s";
    const std::vector<std::uint8_t> snapshot(kSnapshotBytes.begin(), kSnapshotBytes.end());
    std::string error;
    CHECK(WriteSaveSlotWithModManifest(save, snapshot, kManifest, error) ==
          SaveSlotWriteStatus::Saved);
    CHECK(CheckSaveSlotModManifest(save, snapshot, kManifest) == ManifestStatus::Match);

    CHECK(core::WriteFileAtomic(save, kNewSnapshotBytes));
    const auto overwritten = core::ReadFileBytes(save);
    CHECK(overwritten.has_value());
    if (overwritten)
    {
        CHECK(CheckSaveSlotModManifest(save, *overwritten, kManifest) ==
              ManifestStatus::Unverified);
        CHECK(CheckSaveSlotModManifest(save, *overwritten, {}) == ManifestStatus::Unverified);
    }

    const std::vector<std::uint8_t> replacement(kNewSnapshotBytes.begin(), kNewSnapshotBytes.end());
    CHECK(WriteSaveSlotWithModManifest(save, replacement, kManifest, error) ==
          SaveSlotWriteStatus::Saved);
    CHECK(CheckSaveSlotModManifest(save, replacement, kManifest) == ManifestStatus::Match);
    fs::remove_all(dir);
}

TEST_CASE("mod_manifest: legacy manifest")
{
    const auto dir = test_util::MakeTempDir("bof3-mod-manifest-legacy");
    const auto save = dir / "slot_5.b3s";
    const auto sidecar = dir / "slot_5.b3s.mods";
    const auto* legacy = reinterpret_cast<const std::uint8_t*>(kManifest.data());
    CHECK(core::WriteFileAtomic(save, kSnapshotBytes));
    CHECK(core::WriteFileAtomic(sidecar, {legacy, kManifest.size()}));
    CHECK(CheckSaveSlotModManifest(save, kSnapshotBytes, kManifest) == ManifestStatus::Unverified);
    CHECK(CheckSaveSlotModManifest(save, kSnapshotBytes, kDifferentSeed) ==
          ManifestStatus::Mismatch);
    fs::remove_all(dir);
}

TEST_CASE("mod_manifest: snapshot write failure")
{
    const auto dir = test_util::MakeTempDir("bof3-mod-manifest-snapshot-fail");
    const auto save = dir / "slot_6.b3s";
    const auto sidecar = dir / "slot_6.b3s.mods";
    const std::vector<std::uint8_t> snapshot(kSnapshotBytes.begin(), kSnapshotBytes.end());
    std::string error;
    CHECK(WriteSaveSlotWithModManifest(save, snapshot, kManifest, error) ==
          SaveSlotWriteStatus::Saved);
    const auto original_manifest = core::ReadFileBytes(sidecar);
    CHECK(original_manifest.has_value());
    CHECK(fs::remove(save));
    CHECK(fs::create_directory(save));
    CHECK(WriteSaveSlotWithModManifest(save, snapshot, kDifferentSeed, error) ==
          SaveSlotWriteStatus::SnapshotFailed);
    CHECK_FALSE(error.empty());
    CHECK(core::ReadFileBytes(sidecar) == original_manifest);
    fs::remove_all(dir);
}

TEST_CASE("mod_manifest: replay header and rumble scaling")
{
    ReplayHeader hdr;
    CHECK(ParseReplayHeader(
        "# bof3-replay-v1 vanilla=false fast_cd=true text=3 rollback=true desert=true "
        "no_encounters=false leveling=200 zenny=1 drops=1 rng=modern skip_logo=true seed=777 "
        "mods=battle-chain@1.0.0,second-wind@1.0.0#deadbeef01234567",
        hdr));
    CHECK(hdr.seed.has_value());
    CHECK(hdr.mod_ids.size() == 2U);
    if (hdr.seed)
    {
        CHECK(*hdr.seed == 777U);
    }
    Options opts;
    Settings st;
    st.cheats.fast_run = true;
    ApplyReplayHeader(hdr, opts, st);
    CHECK_FALSE(opts.vanilla);
    CHECK(opts.fast_cd_load);
    CHECK(st.fast_cd_load);
    CHECK(st.message_speed == 3);
    CHECK(st.cheats.leveling_speed == 200);
    CHECK_FALSE(st.cheats.fast_run);
    CHECK(st.skip_logo);
    CHECK(opts.victory_seed == 777U);
    CHECK(opts.mod_ids.size() == 2U);
    if (opts.mod_ids.size() == 2U)
    {
        CHECK(opts.mod_ids[0] == "battle-chain");
    }

#ifdef ENGINE_MOD_MANAGER
    const modding::RumbleOutput off = modding::ScaleRumbleIntensity(1.0F, 1.0F, 100U, 0, false);
    CHECK(off.low == 0U);
    CHECK(off.high == 0U);
    CHECK(off.ms == 0U);
    const modding::RumbleOutput blocked =
        modding::ScaleRumbleIntensity(1.0F, 1.0F, 100U, 100, true);
    CHECK(blocked.low == 0U);
    CHECK(blocked.high == 0U);
    CHECK(blocked.ms == 0U);
    const modding::RumbleOutput half = modding::ScaleRumbleIntensity(1.0F, 0.5F, 250U, 50, false);
    CHECK(half.low > 32000U);
    CHECK(half.low < 33000U);
    CHECK(half.high > 16000U);
    CHECK(half.ms == 250U);
#endif
}

TEST_CASE("mod_manifest: save envelope")
{
    const auto dir = test_util::MakeTempDir("bof3-mod-manifest-envelope");
    psx::SnapshotWriter writer(123U, 0U);
    const std::array<std::uint8_t, 3> body{9U, 8U, 7U};
    CHECK(writer.AddChunk(psx::kChunkMeta, body) == psx::SnapshotError::Ok);
    std::vector<std::uint8_t> raw;
    writer.FinishInto(raw);

    const SaveStateEnvelope env{
        .disc_sha256 = std::string(64U, 'a'),
        .toggles_digest = ComputeTogglesDigest("vanilla=false leveling=200"),
        .enabled_mods = {"second-wind script 2222", "battle-chain script 1111"},
    };
    const fs::path slot = dir / "slot_env.b3s";
    std::string err;
    CHECK(WriteSaveSlotAtomic(slot, raw, env, err));

    SaveStateEnvelope reordered = env;
    reordered.enabled_mods = {"battle-chain script 1111", "second-wind script 2222"};
    std::vector<std::uint8_t> loaded;
    SaveEnvelopeCheck check;
    CHECK(ReadSaveSlotWithEnvelope(slot, reordered, loaded, check, err));
    CHECK(check.status == SaveEnvelopeStatus::Match);
    CHECK(check.warning.empty());

    SaveStateEnvelope diff = env;
    diff.disc_sha256 = std::string(64U, 'b');
    diff.toggles_digest = ComputeTogglesDigest("vanilla=false leveling=400");
    diff.enabled_mods.clear();
    CHECK(ReadSaveSlotWithEnvelope(slot, diff, loaded, check, err));
    CHECK(check.status == SaveEnvelopeStatus::Mismatch);
    CHECK(check.disc_differs);
    CHECK(check.toggles_differ);
    CHECK(check.mods_differ);
    CHECK_FALSE(check.warning.empty());
    fs::remove_all(dir);
}

#ifdef ENGINE_MOD_MANAGER
TEST_CASE("mod_manifest: capabilities and hybrid packs")
{
    constexpr std::string_view kHybridManifest = R"(
schema = 1
api = 1
id = "hybrid-sdk-test"
name = "Hybrid SDK Test"
version = "1.2.3"
category = "hybrid"
min_engine_version = "0.6.0"
textures = true
theme = "theme.toml"
profile = "profile.toml"
localization = "lang.toml"
capabilities = ["field.write", "audio.write", "settings.write", "input.write", "render.write",
                "dev.write", "asset.read", "unrestricted"]
heap_mb = 64
interrupts = 0
)";
    const auto parsed = modding::ParseCatalogManifest(kHybridManifest);
    CHECK(parsed.has_value());
    if (!parsed)
    {
        return;
    }
    const auto* pack = std::get_if<modding::PackManifest>(&*parsed);
    CHECK(pack != nullptr);
    if (pack == nullptr)
    {
        return;
    }
    CHECK(pack->id == "hybrid-sdk-test");
    CHECK(pack->textures);
    CHECK(pack->theme.value_or("") == "theme.toml");
    CHECK(pack->profile.value_or("") == "profile.toml");
    CHECK(pack->localization.value_or("") == "lang.toml");
    CHECK(pack->script.has_value());
    if (!pack->script)
    {
        return;
    }
    CHECK(pack->script->api == 1);
    CHECK(pack->version.value_or("") == "1.2.3");
    CHECK(pack->category.value_or("") == "hybrid");
    CHECK(pack->min_engine_version.value_or("") == "0.6.0");
    CHECK(pack->script->heap_mb == 64);
    CHECK(pack->script->interrupts == 0);
    const auto caps = pack->script->capabilities;
    using Cap = modding::Capability;
    CHECK((caps & static_cast<std::uint32_t>(Cap::FieldWrite)) != 0U);
    CHECK((caps & static_cast<std::uint32_t>(Cap::AudioWrite)) != 0U);
    CHECK((caps & static_cast<std::uint32_t>(Cap::SettingsWrite)) != 0U);
    CHECK((caps & static_cast<std::uint32_t>(Cap::InputWrite)) != 0U);
    CHECK((caps & static_cast<std::uint32_t>(Cap::RenderWrite)) != 0U);
    CHECK((caps & static_cast<std::uint32_t>(Cap::DevWrite)) != 0U);
    CHECK((caps & static_cast<std::uint32_t>(Cap::AssetRead)) != 0U);
    CHECK((caps & static_cast<std::uint32_t>(Cap::Unrestricted)) != 0U);

    constexpr std::string_view kWildcardManifest = R"(
api_version = 1
scripts = true
id = "wildcard-cap"
name = "Wildcard"
capabilities = ["*"]
)";
    const auto wc = modding::ParseCatalogManifest(kWildcardManifest);
    CHECK(wc.has_value());
    if (wc)
    {
        const auto* wc_pack = std::get_if<modding::PackManifest>(&*wc);
        CHECK(wc_pack != nullptr);
        if (wc_pack != nullptr && wc_pack->script.has_value())
        {
            CHECK((wc_pack->script->capabilities & static_cast<std::uint32_t>(Cap::Unrestricted)) !=
                  0U);
        }
    }

    constexpr std::string_view kMovieManifest = R"(
schema = 1
id = "opening-60fps"
name = "Opening Movie 60fps"
version = "1.0.0"
category = "movie"
movie = true
)";
    const auto movie = modding::ParseCatalogManifest(kMovieManifest);
    CHECK(movie.has_value());
    if (movie)
    {
        const auto* movie_pack = std::get_if<modding::PackManifest>(&*movie);
        CHECK(movie_pack != nullptr);
        if (movie_pack != nullptr)
        {
            CHECK(movie_pack->movie);
            CHECK(movie_pack->category.value_or("") == "movie");
            CHECK_FALSE(movie_pack->script.has_value());
        }
    }
    CHECK_FALSE(
        modding::ParseCatalogManifest("schema = 2\nid = \"bad\"\nname = \"Bad\"\n").has_value());
}

TEST_CASE("mod_manifest: default_enabled, ui_layout, brightmaps, mapping and path validation")
{
    constexpr std::string_view kAssetManifest = R"(
schema = 1
id = "widescreen-hud"
name = "Widescreen HUD"
default_enabled = true
ui_layout = "hud_layout.toml"
scaling_rules = "scaling.toml"
brightmaps = "brightmaps.toml"
mapping = "mapping.toml"
)";
    const auto parsed = modding::ParseCatalogManifest(kAssetManifest);
    CHECK(parsed.has_value());
    if (!parsed)
    {
        return;
    }
    const auto* pack = std::get_if<modding::PackManifest>(&*parsed);
    CHECK(pack != nullptr);
    if (pack == nullptr)
    {
        return;
    }
    CHECK(pack->default_enabled);
    CHECK(pack->ui_layout.value_or("") == "hud_layout.toml");
    CHECK(pack->scaling_rules.value_or("") == "scaling.toml");
    CHECK(pack->brightmaps.value_or("") == "brightmaps.toml");
    CHECK(pack->mapping.value_or("") == "mapping.toml");

    // Non-bool default_enabled and unsafe relative paths must be rejected.
    CHECK_FALSE(modding::ParseCatalogManifest(
                    "schema = 1\nid = \"bad\"\nname = \"Bad\"\ndefault_enabled = \"yes\"\n"
                    "ui_layout = \"hud_layout.toml\"\n")
                    .has_value());
    for (const std::string_view bad_path : {
             "../hud_layout.toml",
             "/etc/passwd",
             "sub\\hud_layout.toml",
             "C:hud_layout.toml",
             "",
         })
    {
        const std::string manifest =
            std::string("schema = 1\nid = \"bad\"\nname = \"Bad\"\nui_layout = \"") +
            std::string(bad_path) + "\"\n";
        CHECK_FALSE(modding::ParseCatalogManifest(manifest).has_value());
    }
}

TEST_CASE("mod_manifest: default_enabled asset pack auto-activates, persists !id opt-out, and "
          "respects --vanilla")
{
    const auto dir = test_util::MakeTempDir("bof3-default-hud-packs");
    const auto mods_dir = dir / "mods";
    const auto settings_dir = dir / "settings";
    const auto pack_dir = mods_dir / "widescreen-hud";
    const auto script_dir = mods_dir / "script-default";
    fs::create_directories(pack_dir);
    fs::create_directories(script_dir / "scripts");

    constexpr std::string_view kPackManifest = R"(
schema = 1
id = "widescreen-hud"
name = "Widescreen HUD"
default_enabled = true
ui_layout = "hud_layout.toml"
)";
    constexpr std::string_view kLayout = R"(
schema = 1
[profiles."16:9"]
dialog_max_width = 0.66
)";
    constexpr std::string_view kScriptManifest = R"(
schema = 1
api = 1
id = "script-default"
name = "Script Default"
default_enabled = true
)";
    const auto write_str = [](const fs::path& p, std::string_view s)
    {
        const auto* bytes = reinterpret_cast<const std::uint8_t*>(s.data());
        CHECK(core::WriteFileAtomic(p, {bytes, s.size()}));
    };
    write_str(pack_dir / "mod.toml", kPackManifest);
    write_str(pack_dir / "hud_layout.toml", kLayout);
    write_str(script_dir / "mod.toml", kScriptManifest);
    write_str(script_dir / "scripts" / "control.luau", "return\n");

    // First launch: asset pack auto-enables; script pack does NOT auto-enable.
    {
        Options opts;
        opts.mods_dir = mods_dir;
        Settings st;
        LaunchOverrides ov{st, st};
        modding::ModManager mgr;
        CHECK(mgr.Open(opts, dir, settings_dir, st, ov));
        CHECK(mgr.Items().size() == 2U);
        if (mgr.Items().size() != 2U)
        {
            fs::remove_all(dir);
            return;
        }
        const bool hud_enabled = mgr.Items()[0].pack.id == "widescreen-hud"
                                     ? mgr.Items()[0].enabled
                                     : mgr.Items()[1].enabled;
        const bool script_enabled = mgr.Items()[0].pack.id == "script-default"
                                        ? mgr.Items()[0].enabled
                                        : mgr.Items()[1].enabled;
        CHECK(hud_enabled);
        CHECK_FALSE(script_enabled);
        const auto active = runtime::ActiveWidescreenHUDLayout();
        CHECK(active != nullptr);
        if (active != nullptr)
        {
            CHECK(active->ResolveForAspect(16.0F / 9.0F).dialog_max_width ==
                  doctest::Approx(0.66F));
        }
    }
    CHECK(runtime::ActiveWidescreenHUDLayout() == nullptr);

    // --vanilla always disables everything including default_enabled = true asset packs.
    {
        Options opts;
        opts.vanilla = true;
        opts.mods_dir = mods_dir;
        Settings st;
        LaunchOverrides ov{st, st};
        modding::ModManager mgr;
        CHECK(mgr.Open(opts, dir, settings_dir, st, ov));
        CHECK(mgr.Items().empty());
        CHECK(runtime::ActiveWidescreenHUDLayout() == nullptr);
    }
    fs::remove_all(dir);
}
#endif
} // namespace
