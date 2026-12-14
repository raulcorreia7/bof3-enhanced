#include "../test_util.h"
#include "base/fs.h"
#include "runtime/saves/saves.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#define CHECK(expr) Check((expr), #expr, __LINE__)

namespace
{
namespace fs = std::filesystem;
using namespace engine;
using ManifestStatus = SaveSlotModManifestStatus;

constexpr std::array<std::uint8_t, 4> kSnapshotBytes{1U, 2U, 3U, 4U};
constexpr std::array<std::uint8_t, 4> kNewSnapshotBytes{1U, 2U, 3U, 5U};
constexpr std::string_view kManifest = "rewards script 0123456789abcdef\nvictory_seed=42\n";
constexpr std::string_view kDifferentFingerprint =
    "rewards script 0123456789abcdee\nvictory_seed=42\n";
constexpr std::string_view kDifferentSeed = "rewards script 0123456789abcdef\nvictory_seed=43\n";

int g_failures = 0;

void Check(bool ok, const char* expression, int line)
{
    if (!ok)
    {
        std::fprintf(stderr, "%s:%d: FAILED: %s\n", __FILE__, line, expression);
        ++g_failures;
    }
}

void TestManifestComparison(const fs::path& dir)
{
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
    CHECK(contents.starts_with("# bof3-save-mods-v2 ") && contents.ends_with(kManifest));
    CHECK(CheckSaveSlotModManifest(save, snapshot, kManifest) == ManifestStatus::Match);
    CHECK(CheckSaveSlotModManifest(save, snapshot, {}) == ManifestStatus::Mismatch);
    CHECK(CheckSaveSlotModManifest(save, snapshot, kDifferentFingerprint) ==
          ManifestStatus::Mismatch);
    CHECK(CheckSaveSlotModManifest(save, snapshot, kDifferentSeed) == ManifestStatus::Mismatch);

    CHECK(WriteSaveSlotWithModManifest(save, snapshot, kDifferentSeed, error) ==
          SaveSlotWriteStatus::Saved);
    CHECK(CheckSaveSlotModManifest(save, snapshot, kDifferentSeed) == ManifestStatus::Match);
    const auto saved_snapshot = core::ReadFileBytes(save);
    CHECK(saved_snapshot && *saved_snapshot == snapshot);
}

void TestManifestCleanup(const fs::path& dir)
{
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
    CHECK(!fs::exists(save));
    CHECK(!fs::exists(sidecar));
}

void TestUnreadableManifest(const fs::path& dir)
{
    const auto save = dir / "slot_3.b3s";
    const auto sidecar = dir / "slot_3.b3s.mods";
    const std::vector<std::uint8_t> snapshot(kSnapshotBytes.begin(), kSnapshotBytes.end());
    std::string error;
    CHECK(fs::create_directory(sidecar));
    CHECK(WriteSaveSlotWithModManifest(save, snapshot, kManifest, error) ==
          SaveSlotWriteStatus::ManifestFailed);
    CHECK(!error.empty());
    const auto saved_snapshot = core::ReadFileBytes(save);
    CHECK(saved_snapshot && *saved_snapshot == snapshot);
    CHECK(CheckSaveSlotModManifest(save, snapshot, kManifest) == ManifestStatus::Unreadable);
    CHECK(fs::is_directory(sidecar));
}

void TestInterruptedManifestUpdate(const fs::path& dir)
{
    const auto save = dir / "slot_4.b3s";
    const std::vector<std::uint8_t> snapshot(kSnapshotBytes.begin(), kSnapshotBytes.end());
    std::string error;
    CHECK(WriteSaveSlotWithModManifest(save, snapshot, kManifest, error) ==
          SaveSlotWriteStatus::Saved);
    CHECK(CheckSaveSlotModManifest(save, snapshot, kManifest) == ManifestStatus::Match);

    CHECK(core::WriteFileAtomic(save, kNewSnapshotBytes));
    const auto overwritten = core::ReadFileBytes(save);
    CHECK(overwritten &&
          CheckSaveSlotModManifest(save, *overwritten, kManifest) == ManifestStatus::Unverified);
    CHECK(overwritten &&
          CheckSaveSlotModManifest(save, *overwritten, {}) == ManifestStatus::Unverified);

    const std::vector<std::uint8_t> replacement(kNewSnapshotBytes.begin(), kNewSnapshotBytes.end());
    CHECK(WriteSaveSlotWithModManifest(save, replacement, kManifest, error) ==
          SaveSlotWriteStatus::Saved);
    CHECK(CheckSaveSlotModManifest(save, replacement, kManifest) == ManifestStatus::Match);
}

void TestLegacyManifest(const fs::path& dir)
{
    const auto save = dir / "slot_5.b3s";
    const auto sidecar = dir / "slot_5.b3s.mods";
    const auto* legacy = reinterpret_cast<const std::uint8_t*>(kManifest.data());
    CHECK(core::WriteFileAtomic(save, kSnapshotBytes));
    CHECK(core::WriteFileAtomic(sidecar, {legacy, kManifest.size()}));
    CHECK(CheckSaveSlotModManifest(save, kSnapshotBytes, kManifest) == ManifestStatus::Unverified);
    CHECK(CheckSaveSlotModManifest(save, kSnapshotBytes, kDifferentSeed) ==
          ManifestStatus::Mismatch);
}

void TestSnapshotWriteFailure(const fs::path& dir)
{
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
    CHECK(!error.empty());
    CHECK(core::ReadFileBytes(sidecar) == original_manifest);
}
} // namespace

int main()
{
    const auto dir = test_util::MakeTempDir("bof3-mod-manifest");
    TestManifestComparison(dir);
    TestManifestCleanup(dir);
    TestUnreadableManifest(dir);
    TestInterruptedManifestUpdate(dir);
    TestLegacyManifest(dir);
    TestSnapshotWriteFailure(dir);
    fs::remove_all(dir);
    return g_failures == 0 ? 0 : 1;
}
