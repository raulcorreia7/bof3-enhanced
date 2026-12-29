#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace runtime
{

inline constexpr std::uint32_t kModernSaveSchemaVersion = 1U;
inline constexpr std::string_view kModernSaveExtension = ".bof3save";
inline constexpr std::string_view kModernCardMarkerFilename = "card.bof3card";
inline constexpr std::string_view kDefaultRetailPs1Filename = "BASLUS-00422BOF301";

enum class SaveBackendKind : std::uint8_t
{
    ClassicMemCard = 0U,
    ModernContainer = 1U,
};

[[nodiscard]] constexpr std::string_view SaveBackendKindName(SaveBackendKind kind) noexcept
{
    switch (kind)
    {
    case SaveBackendKind::ClassicMemCard:
        return "classic_memcard";
    case SaveBackendKind::ModernContainer:
        return "modern_container";
    }
    return "unknown";
}

enum class SaveStoreErrorCode : std::uint8_t
{
    InvalidArgument = 0U,
    NotFound,
    CapacityExceeded,
    CorruptData,
    ChecksumMismatch,
    UnsupportedFeature,
    IOError,
};

[[nodiscard]] constexpr std::string_view SaveStoreErrorCodeName(SaveStoreErrorCode code) noexcept
{
    switch (code)
    {
    case SaveStoreErrorCode::InvalidArgument:
        return "invalid_argument";
    case SaveStoreErrorCode::NotFound:
        return "not_found";
    case SaveStoreErrorCode::CapacityExceeded:
        return "capacity_exceeded";
    case SaveStoreErrorCode::CorruptData:
        return "corrupt_data";
    case SaveStoreErrorCode::ChecksumMismatch:
        return "checksum_mismatch";
    case SaveStoreErrorCode::UnsupportedFeature:
        return "unsupported_feature";
    case SaveStoreErrorCode::IOError:
        return "io_error";
    }
    return "unknown";
}

struct SaveStoreError
{
    SaveStoreErrorCode code = SaveStoreErrorCode::InvalidArgument;
    std::string message;
};

struct SaveSection
{
    std::string id;
    std::uint32_t schema_version = 1U;
    std::vector<std::uint8_t> payload;
};

struct SavePartyMemberPreview
{
    std::string name;
    std::int64_t level = 0;
    std::int64_t hp = 0;
    std::int64_t max_hp = 0;
};

struct SavePreview
{
    std::string area;
    std::int64_t currency = 0;
    std::vector<SavePartyMemberPreview> party;
    std::vector<std::string> mod_badges;
};

struct SaveMetadata
{
    std::string slot_id;
    std::string ps1_filename;
    std::string title;
    std::string game_id;
    std::int64_t updated_unix_sec = 0;
    std::uint64_t playtime_ms = 0U;
    SavePreview preview{};
    std::vector<std::pair<std::string, std::string>> attributes;
};

struct BackupOptions
{
    std::filesystem::path backup_dir;
};

struct SaveRecord
{
    SaveMetadata meta;
    std::vector<std::uint8_t> retail_payload;
    std::vector<SaveSection> sections;

    [[nodiscard]] const SaveSection* FindSection(std::string_view id) const noexcept;
    void UpsertSection(SaveSection section);
    bool RemoveSection(std::string_view id);
};

struct SaveSlotInfo
{
    SaveMetadata meta;
    std::uint64_t retail_bytes = 0U;
    std::size_t section_count = 0U;
    SaveBackendKind backend = SaveBackendKind::ModernContainer;
};

class ISaveStore
{
public:
    virtual ~ISaveStore() = default;

    [[nodiscard]] virtual SaveBackendKind Kind() const noexcept = 0;
    [[nodiscard]] virtual bool SupportsExtensions() const noexcept = 0;
    [[nodiscard]] virtual std::optional<std::size_t> MaxSlots() const noexcept = 0;

    [[nodiscard]] virtual std::expected<std::vector<SaveSlotInfo>, SaveStoreError>
    ListSlots() const = 0;
    [[nodiscard]] virtual std::expected<SaveRecord, SaveStoreError>
    LoadSlot(std::string_view slot_id) const = 0;
    [[nodiscard]] virtual std::expected<void, SaveStoreError>
    SaveSlot(const SaveRecord& record) = 0;
    [[nodiscard]] virtual std::expected<void, SaveStoreError>
    DeleteSlot(std::string_view slot_id) = 0;

protected:
    explicit ISaveStore(std::filesystem::path location = {}) : m_location(std::move(location)) {}

    std::filesystem::path m_location;

private:
    friend std::expected<void, SaveStoreError> MoveSaveSlot(ISaveStore&, std::string_view,
                                                            ISaveStore&, std::string_view,
                                                            const BackupOptions&);
};

class ClassicMemCardSaveStore final : public ISaveStore
{
public:
    explicit ClassicMemCardSaveStore(std::filesystem::path memcard_path);

    [[nodiscard]] const std::filesystem::path& Path() const noexcept { return m_location; }

    [[nodiscard]] SaveBackendKind Kind() const noexcept override
    {
        return SaveBackendKind::ClassicMemCard;
    }

    [[nodiscard]] bool SupportsExtensions() const noexcept override { return false; }

    [[nodiscard]] std::optional<std::size_t> MaxSlots() const noexcept override;

    [[nodiscard]] std::expected<std::vector<SaveSlotInfo>, SaveStoreError>
    ListSlots() const override;
    [[nodiscard]] std::expected<SaveRecord, SaveStoreError>
    LoadSlot(std::string_view slot_id) const override;
    [[nodiscard]] std::expected<void, SaveStoreError> SaveSlot(const SaveRecord& record) override;
    [[nodiscard]] std::expected<void, SaveStoreError> DeleteSlot(std::string_view slot_id) override;
};

class ModernSaveStore final : public ISaveStore
{
public:
    explicit ModernSaveStore(std::filesystem::path root_dir);

    [[nodiscard]] const std::filesystem::path& RootDir() const noexcept { return m_location; }

    [[nodiscard]] SaveBackendKind Kind() const noexcept override
    {
        return SaveBackendKind::ModernContainer;
    }

    [[nodiscard]] bool SupportsExtensions() const noexcept override { return true; }

    [[nodiscard]] std::optional<std::size_t> MaxSlots() const noexcept override
    {
        return std::nullopt;
    }

    [[nodiscard]] std::expected<std::vector<SaveSlotInfo>, SaveStoreError>
    ListSlots() const override;
    [[nodiscard]] std::expected<SaveRecord, SaveStoreError>
    LoadSlot(std::string_view slot_id) const override;
    [[nodiscard]] std::expected<void, SaveStoreError> SaveSlot(const SaveRecord& record) override;
    [[nodiscard]] std::expected<void, SaveStoreError> DeleteSlot(std::string_view slot_id) override;
};

[[nodiscard]] std::unique_ptr<ISaveStore> MakeSaveStore(SaveBackendKind kind,
                                                        std::filesystem::path location);

[[nodiscard]] std::expected<std::vector<std::uint8_t>, SaveStoreError>
SerializeModernSave(const SaveRecord& record);

[[nodiscard]] std::expected<SaveRecord, SaveStoreError>
DeserializeModernSave(std::span<const std::uint8_t> bytes);

[[nodiscard]] std::expected<std::size_t, SaveStoreError>
ImportMemCardToStore(const std::filesystem::path& memcard_path, ISaveStore& dst_store,
                     std::string_view slot_prefix = {});

[[nodiscard]] std::expected<void, SaveStoreError>
ExportRetailSliceToMemCard(const ISaveStore& src_store, std::string_view slot_id,
                           const std::filesystem::path& memcard_path, int target_mcr_slot,
                           std::string_view fallback_ps1_filename = kDefaultRetailPs1Filename);

[[nodiscard]] std::expected<std::filesystem::path, SaveStoreError>
BackupSaveSlot(const ISaveStore& store, std::string_view slot_id, const BackupOptions& options);

[[nodiscard]] std::expected<void, SaveStoreError>
CopySaveSlot(const ISaveStore& src_store, std::string_view src_slot_id, ISaveStore& dst_store,
             std::string_view dst_slot_id, const BackupOptions& options = {});

[[nodiscard]] std::expected<void, SaveStoreError>
MoveSaveSlot(ISaveStore& src_store, std::string_view src_slot_id, ISaveStore& dst_store,
             std::string_view dst_slot_id, const BackupOptions& options = {});

[[nodiscard]] std::expected<void, SaveStoreError>
SwapSaveSlots(ISaveStore& store_a, std::string_view slot_a, ISaveStore& store_b,
              std::string_view slot_b, const BackupOptions& options = {});

[[nodiscard]] std::expected<std::filesystem::path, SaveStoreError>
DeleteSaveSlotWithBackup(ISaveStore& store, std::string_view slot_id, const BackupOptions& options);

[[nodiscard]] std::expected<std::vector<std::filesystem::path>, SaveStoreError>
ListModernCardStores(const std::filesystem::path& cards_root);

[[nodiscard]] std::expected<std::filesystem::path, SaveStoreError>
CreateModernCardStore(const std::filesystem::path& cards_root, std::string_view card_name);

} // namespace runtime
