#include "../test_util.h"
#include "compat/psx/state/snapshot.h"
#include "engine/core/fs/fs.h"
#include "engine/core/log/log.h"
#include "engine/input/keybindings.h"
#include "engine/modding/script/manifest.h"
#include "engine/saves/saves.h"
#include "engine/settings/options.h"
#ifdef ENGINE_MOD_MANAGER
  #include "engine/layout/hud_layout.h"
  #include "engine/modding/mod_manager.h"
  #include "engine/modding/script_session.h"
#endif

#include <array>
#include <cstdint>
#include <doctest.h>
#include <filesystem>
#include <format>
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
    CHECK(core::fs::WriteFileAtomic(save, kSnapshotBytes));
    CHECK(CheckSaveSlotModManifest(save, snapshot, {}) == ManifestStatus::Match);
    CHECK(CheckSaveSlotModManifest(save, snapshot, kManifest) == ManifestStatus::Mismatch);

    CHECK(WriteSaveSlotWithModManifest(save, snapshot, kManifest, error) ==
          SaveSlotWriteStatus::Saved);
    const auto saved = core::fs::ReadFileBytes(sidecar);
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
    const auto saved_snapshot = core::fs::ReadFileBytes(save);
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
    const auto saved_snapshot = core::fs::ReadFileBytes(save);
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

    CHECK(core::fs::WriteFileAtomic(save, kNewSnapshotBytes));
    const auto overwritten = core::fs::ReadFileBytes(save);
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
    CHECK(core::fs::WriteFileAtomic(save, kSnapshotBytes));
    CHECK(core::fs::WriteFileAtomic(sidecar, {legacy, kManifest.size()}));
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
    const auto original_manifest = core::fs::ReadFileBytes(sidecar);
    CHECK(original_manifest.has_value());
    CHECK(fs::remove(save));
    CHECK(fs::create_directory(save));
    CHECK(WriteSaveSlotWithModManifest(save, snapshot, kDifferentSeed, error) ==
          SaveSlotWriteStatus::SnapshotFailed);
    CHECK_FALSE(error.empty());
    CHECK(core::fs::ReadFileBytes(sidecar) == original_manifest);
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
        .prototype_digest_sha256 = std::string(64U, 'c'),
        .prototype_live_diff = {0x42U, 0x50U, 0x47U, 0x44U, 0x01U, 0x00U},
        .mod_storage = {0x42U, 0x33U, 0x4DU, 0x53U, 0x01U, 0x02U},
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

    SaveStateEnvelope decoded_env;
    CHECK(ReadSaveEnvelope(loaded, decoded_env) == SaveEnvelopeStatus::Match);
    CHECK(decoded_env.prototype_digest_sha256 == env.prototype_digest_sha256);
    CHECK(decoded_env.prototype_live_diff == env.prototype_live_diff);
    CHECK(decoded_env.mod_storage == env.mod_storage);

    SaveStateEnvelope many = env;
    for (std::size_t i = 0; i < 2049U; ++i)
    {
        many.enabled_mods.push_back(std::format("mod-{} script {}", i, many.disc_sha256));
    }
    CHECK(WriteSaveSlotAtomic(slot, raw, many, err));
    CHECK(ReadSaveSlotWithEnvelope(slot, many, loaded, check, err));
    CHECK(check.status == SaveEnvelopeStatus::Match);

    SaveStateEnvelope diff = env;
    diff.disc_sha256 = std::string(64U, 'b');
    diff.toggles_digest = ComputeTogglesDigest("vanilla=false leveling=400");
    diff.enabled_mods.clear();
    diff.prototype_digest_sha256 = std::string(64U, 'd');
    CHECK(ReadSaveSlotWithEnvelope(slot, diff, loaded, check, err));
    CHECK(check.status == SaveEnvelopeStatus::Mismatch);
    CHECK(check.disc_differs);
    CHECK(check.toggles_differ);
    CHECK(check.mods_differ);
    CHECK(check.prototype_digest_differs);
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
heap_mb = 1024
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
    CHECK(pack->script->heap_mb == 1024);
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
        CHECK(core::fs::WriteFileAtomic(p, {bytes, s.size()}));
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

TEST_CASE("mod_manifest: LoadOrder indexing, tie-breaking, duplicate IDs, and errors")
{
    CHECK(modding::LoadOrder({}).value() == std::vector<std::size_t>{});

    // Reverse dependency chain of 256 mods must resolve to 255, 254, ..., 0.
    {
        constexpr std::size_t kCount = 256U;
        std::vector<std::string> ids;
        std::vector<modding::ModOrder> manifests(kCount);
        std::vector<modding::Node> nodes;
        ids.reserve(kCount);
        nodes.reserve(kCount);
        for (std::size_t i = 0; i < kCount; ++i)
        {
            ids.push_back(std::format("mod-{:04}", i));
        }
        for (std::size_t i = 0; i < kCount; ++i)
        {
            if (i + 1U < kCount)
            {
                manifests[i].dependencies.push_back(
                    {ids[i + 1U], modding::DependencyKind::Required});
            }
            nodes.push_back({ids[i], &manifests[i]});
        }
        const auto order = modding::LoadOrder(nodes);
        CHECK(order.has_value());
        if (order && order->size() == kCount)
        {
            for (std::size_t i = 0; i < kCount; ++i)
            {
                CHECK((*order)[i] == kCount - 1U - i);
            }
        }
        else
        {
            CHECK(order.has_value());
            if (order)
            {
                CHECK(order->size() == kCount);
            }
        }
    }

    // Deterministic lexicographical tie-breaking with optional and unordered edges.
    {
        modding::ModOrder m_delta;
        m_delta.dependencies.push_back({"bravo", modding::DependencyKind::Required});
        m_delta.dependencies.push_back({"alpha", modding::DependencyKind::Optional});
        m_delta.dependencies.push_back({"absent-opt", modding::DependencyKind::Optional});
        modding::ModOrder m_alpha;
        modding::ModOrder m_charlie;
        m_charlie.dependencies.push_back({"delta", modding::DependencyKind::Unordered});
        modding::ModOrder m_bravo;
        const std::array nodes{
            modding::Node{"delta", &m_delta},
            modding::Node{"alpha", &m_alpha},
            modding::Node{"charlie", &m_charlie},
            modding::Node{"bravo", &m_bravo},
        };
        const auto order = modding::LoadOrder(nodes);
        CHECK(order.has_value());
        if (order)
        {
            CHECK(*order == std::vector<std::size_t>{1U, 3U, 2U, 0U});
        }
    }

    // Duplicate IDs keep first matching index for lookup and smaller index for ties.
    {
        modding::ModOrder empty;
        modding::ModOrder needs_dup;
        needs_dup.dependencies.push_back({"dup", modding::DependencyKind::Required});
        const std::array nodes{
            modding::Node{"dup", &empty},
            modding::Node{"dup", &empty},
            modding::Node{"leaf", &needs_dup},
        };
        const auto order = modding::LoadOrder(nodes);
        CHECK(order.has_value());
        if (order)
        {
            CHECK(*order == std::vector<std::size_t>{0U, 1U, 2U});
        }
    }

    // Missing unordered, incompatible, self-dependency, and cycle error messages.
    {
        modding::ModOrder missing_unordered;
        missing_unordered.dependencies.push_back({"core", modding::DependencyKind::Unordered});
        const std::array missing_nodes{modding::Node{"solo", &missing_unordered}};
        const auto missing_res = modding::LoadOrder(missing_nodes);
        CHECK_FALSE(missing_res.has_value());
        if (!missing_res)
        {
            CHECK(missing_res.error() == "solo requires core");
        }

        modding::ModOrder empty;
        modding::ModOrder conflict;
        conflict.dependencies.push_back({"base", modding::DependencyKind::Incompatible});
        const std::array conflict_nodes{
            modding::Node{"base", &empty},
            modding::Node{"clash", &conflict},
        };
        const auto conflict_res = modding::LoadOrder(conflict_nodes);
        CHECK_FALSE(conflict_res.has_value());
        if (!conflict_res)
        {
            CHECK(conflict_res.error() == "clash is incompatible with base");
        }

        modding::ModOrder self_opt;
        self_opt.dependencies.push_back({"loop", modding::DependencyKind::Optional});
        const std::array self_nodes{modding::Node{"loop", &self_opt}};
        const auto self_res = modding::LoadOrder(self_nodes);
        CHECK_FALSE(self_res.has_value());
        if (!self_res)
        {
            CHECK(self_res.error() == "Mod dependencies form a cycle");
        }

        modding::ModOrder cycle_a;
        cycle_a.dependencies.push_back({"b", modding::DependencyKind::Required});
        modding::ModOrder cycle_b;
        cycle_b.dependencies.push_back({"a", modding::DependencyKind::Required});
        const std::array cycle_nodes{
            modding::Node{"a", &cycle_a},
            modding::Node{"b", &cycle_b},
        };
        const auto cycle_res = modding::LoadOrder(cycle_nodes);
        CHECK_FALSE(cycle_res.has_value());
        if (!cycle_res)
        {
            CHECK(cycle_res.error() == "Mod dependencies form a cycle");
        }
    }
}

TEST_CASE("mod_manifest: ModManager Activate reverse chain and single dep warnings")
{
    const auto write_script_mod =
        [](const fs::path& mods_dir, std::string_view id, std::string_view deps_toml)
    {
        const fs::path pack_dir = mods_dir / id;
        fs::create_directories(pack_dir / "scripts");
        const std::string manifest =
            std::format("schema = 1\napi = 1\nid = \"{}\"\nname = \"{}\"\n{}\n", id, id, deps_toml);
        const auto* mbytes = reinterpret_cast<const std::uint8_t*>(manifest.data());
        CHECK(core::fs::WriteFileAtomic(pack_dir / "mod.toml", {mbytes, manifest.size()}));
        constexpr std::string_view kScript = "return\n";
        const auto* sbytes = reinterpret_cast<const std::uint8_t*>(kScript.data());
        CHECK(core::fs::WriteFileAtomic(pack_dir / "scripts" / "control.luau",
                                        {sbytes, kScript.size()}));
    };
    const auto current_seq = []() -> std::uint64_t
    {
        core::Log::Flush();
        std::vector<core::LogEntry> ring;
        core::Log::ReadRing(0U, ring);
        return ring.empty() ? 0U : ring.back().seq;
    };
    const auto collect_mod_warns = [](std::uint64_t since_seq) -> std::vector<std::string>
    {
        core::Log::Flush();
        std::vector<core::LogEntry> ring;
        core::Log::ReadRing(since_seq, ring);
        std::vector<std::string> warns;
        for (const auto& entry : ring)
        {
            if (entry.level == core::LogLevel::Warn && entry.category == "mods")
            {
                warns.push_back(entry.message);
            }
        }
        return warns;
    };

    const auto prev_level = core::Log::GetLevel();
    if (prev_level < core::LogLevel::Warn)
    {
        core::Log::SetLevel(core::LogLevel::Warn);
    }

    // 256-mod reverse chain must activate every mod with zero warning lines.
    {
        const auto dir = test_util::MakeTempDir("bof3-activate-rev-256");
        const auto mods_dir = dir / "mods";
        Options opts;
        opts.mods_dir = mods_dir;
        opts.offscreen = true;
        for (std::size_t i = 0; i < 256U; ++i)
        {
            const std::string id = std::format("mod-{:04}", i);
            const std::string deps =
                i + 1U < 256U ? std::format("dependencies = [\"mod-{:04}\"]", i + 1U) : "";
            write_script_mod(mods_dir, id, deps);
            opts.mod_ids.push_back(id);
        }
        const std::uint64_t seq = current_seq();
        Settings st;
        LaunchOverrides ov{st, st};
        modding::ModManager mgr;
        CHECK(mgr.Open(opts, dir, dir / "settings", st, ov));
        CHECK(mgr.Items().size() == 256U);
        const auto order = mgr.LoadOrder();
        CHECK(order.size() == 256U);
        if (order.size() == 256U)
        {
            CHECK(order.front() == 255U);
            CHECK(order.back() == 0U);
        }
        CHECK(collect_mod_warns(seq).empty());
        fs::remove_all(dir);
    }

    // Valid chain + missing dep + optional 3-cycle + incompatible pair emit one warning each.
    {
        const auto dir = test_util::MakeTempDir("bof3-activate-single-warn");
        const auto mods_dir = dir / "mods";
        Options opts;
        opts.mods_dir = mods_dir;
        opts.offscreen = true;
        for (std::size_t i = 0; i < 16U; ++i)
        {
            const std::string id = std::format("chain-{:02}", i);
            const std::string deps =
                i + 1U < 16U ? std::format("dependencies = [\"chain-{:02}\"]", i + 1U) : "";
            write_script_mod(mods_dir, id, deps);
            opts.mod_ids.push_back(id);
        }
        write_script_mod(mods_dir, "orphan", "dependencies = [\"missing-dep\"]");
        write_script_mod(mods_dir, "opt-a", "dependencies = [\"? opt-b\"]");
        write_script_mod(mods_dir, "opt-b", "dependencies = [\"? opt-c\"]");
        write_script_mod(mods_dir, "opt-c", "dependencies = [\"? opt-a\"]");
        write_script_mod(mods_dir, "inc-a", "dependencies = [\"! inc-b\"]");
        write_script_mod(mods_dir, "inc-b", "");
        for (const std::string_view id : {"orphan", "opt-a", "opt-b", "opt-c", "inc-a", "inc-b"})
        {
            opts.mod_ids.emplace_back(id);
        }
        const std::uint64_t seq = current_seq();
        Settings st;
        LaunchOverrides ov{st, st};
        modding::ModManager mgr;
        CHECK_FALSE(mgr.Open(opts, dir, dir / "settings", st, ov));
        CHECK(mgr.LoadOrder().size() == 19U);
        const auto warns = collect_mod_warns(seq);
        auto count_msg = [&warns](std::string_view target)
        {
            std::size_t n = 0;
            for (const auto& w : warns)
            {
                n += (w == target) ? 1U : 0U;
            }
            return n;
        };
        CHECK(count_msg("inc-a is incompatible with inc-b") == 1U);
        CHECK(count_msg("Mod dependencies form a cycle") == 1U);
        CHECK(count_msg("orphan requires missing-dep") == 1U);
        fs::remove_all(dir);
    }

    core::Log::SetLevel(prev_level);
}
#endif
} // namespace
