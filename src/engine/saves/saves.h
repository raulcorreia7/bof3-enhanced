#pragma once

#include "compat/psx/state/snapshot.h"

#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace psx
{
class IDiscSource;
class IVideo;
}

namespace runtime
{
class DiskWorker;

inline constexpr int kSaveStateSlotCount = 10;
inline constexpr std::uint32_t kSaveThumbWidth = 160U;
inline constexpr std::uint32_t kSaveThumbHeight = 120U;
inline constexpr psx::ChunkID kChunkSlot = psx::MakeChunkID('S', 'L', 'O', 'T');
inline constexpr psx::ChunkID kChunkEnvelope = psx::MakeChunkID('E', 'N', 'V', 'L');

struct SaveStateEnvelope
{
    std::string disc_sha256{};
    std::string toggles_digest{};
    std::vector<std::string> enabled_mods{};
    std::string prototype_digest_sha256{};
    std::vector<std::uint8_t> prototype_live_diff{};
    std::vector<std::uint8_t> mod_storage{};
};

enum class SaveEnvelopeStatus : std::uint8_t
{
    Match,
    Missing,
    Mismatch,
    Invalid,
};

struct SaveEnvelopeCheck
{
    SaveEnvelopeStatus status = SaveEnvelopeStatus::Missing;
    bool disc_differs = false;
    bool toggles_differ = false;
    bool mods_differ = false;
    bool prototype_digest_differs = false;
    std::string warning{};
};

struct SnapshotSlotMeta
{
    std::uint32_t frame = 0;
    std::int64_t timestamp_sec = 0;
    std::uint32_t thumb_w = 0;
    std::uint32_t thumb_h = 0;
    std::span<const std::uint8_t> thumb_rgb;
};

struct SaveSlotSummary
{
    int slot = 0;
    bool occupied = false;
    bool corrupted = false;
    std::uint32_t frame = 0;
    std::int64_t timestamp_sec = 0;
    std::uint32_t thumb_w = 0;
    std::uint32_t thumb_h = 0;
    std::vector<std::uint8_t> thumb_rgb{};
    std::string error{};
};

[[nodiscard]] std::filesystem::path SaveStatePath(const std::filesystem::path& save_dir, int slot);

[[nodiscard]] std::filesystem::path SuspendStatePath(const std::filesystem::path& save_dir);

enum class SuspendStateStatus : std::uint8_t
{
    Missing,
    Present,
    Failed,
};

[[nodiscard]] SuspendStateStatus InspectSuspendState(const std::filesystem::path& path);

[[nodiscard]] std::filesystem::path AutoSaveStatePath(const std::filesystem::path& save_dir);

[[nodiscard]] std::vector<std::uint8_t> DownscaleRgb24(std::span<const std::uint8_t> src_rgb,
                                                       int src_w, int src_h, std::uint32_t dst_w,
                                                       std::uint32_t dst_h);

[[nodiscard]] SaveSlotSummary InspectSaveSlotFile(const std::filesystem::path& path, int slot);

[[nodiscard]] psx::SnapshotError AttachSlotMeta(std::span<const std::uint8_t> snapshot_bytes,
                                                const SnapshotSlotMeta& meta,
                                                std::vector<std::uint8_t>& out_bytes);

[[nodiscard]] std::string ComputeDiscIdentitySHA256(psx::IDiscSource& disc,
                                                    std::string_view boot_exe = {});
[[nodiscard]] std::string ComputeTogglesDigest(std::string_view rules_text);
[[nodiscard]] psx::SnapshotError AttachSaveEnvelope(std::span<const std::uint8_t> snapshot_bytes,
                                                    const SaveStateEnvelope& envelope,
                                                    std::vector<std::uint8_t>& out_bytes);
[[nodiscard]] SaveEnvelopeStatus ReadSaveEnvelope(std::span<const std::uint8_t> snapshot_bytes,
                                                  SaveStateEnvelope& out);
[[nodiscard]] SaveEnvelopeCheck CompareSaveEnvelope(const SaveStateEnvelope& saved,
                                                    const SaveStateEnvelope& current);
[[nodiscard]] bool WriteSaveSlotAtomic(const std::filesystem::path& path,
                                       std::span<const std::uint8_t> snapshot_bytes,
                                       const SaveStateEnvelope& envelope, std::string& error_out);
[[nodiscard]] bool ReadSaveSlotWithEnvelope(const std::filesystem::path& path,
                                            const SaveStateEnvelope& current,
                                            std::vector<std::uint8_t>& bytes_out,
                                            SaveEnvelopeCheck& check_out, std::string& error_out);

[[nodiscard]] bool PreviewSnapshotVisuals(std::span<const std::uint8_t> snapshot_bytes,
                                          psx::IVideo& video);

[[nodiscard]] bool WriteSnapshotBytes(const std::filesystem::path& path,
                                      std::vector<std::uint8_t> bytes, DiskWorker* worker = nullptr,
                                      std::string* error_out = nullptr);

enum class SaveSlotModManifestStatus : std::uint8_t
{
    Match,
    Mismatch,
    Unverified,
    Unreadable,
};

enum class SaveSlotWriteStatus : std::uint8_t
{
    Saved,
    SnapshotFailed,
    ManifestFailed,
};

[[nodiscard]] SaveSlotWriteStatus WriteSaveSlotWithModManifest(const std::filesystem::path& path,
                                                               std::vector<std::uint8_t> snapshot,
                                                               std::string_view manifest,
                                                               std::string& error_out);

[[nodiscard]] SaveSlotModManifestStatus
CheckSaveSlotModManifest(const std::filesystem::path& path, std::span<const std::uint8_t> snapshot,
                         std::string_view manifest);

[[nodiscard]] psx::SnapshotError WriteSaveSlotArchive(const std::filesystem::path& path,
                                                      const psx::SnapshotArchive& archive,
                                                      std::string& error_out);

[[nodiscard]] psx::SnapshotError ReadSaveSlotArchive(const std::filesystem::path& path,
                                                     psx::SnapshotArchive& archive_out,
                                                     std::string& error_out);

[[nodiscard]] bool DeleteSaveSlotFile(const std::filesystem::path& path);

[[nodiscard]] std::string FormatSlotTimestamp(std::int64_t timestamp_sec);

}
