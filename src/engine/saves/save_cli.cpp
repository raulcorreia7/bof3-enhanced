#include "engine/saves/save_cli.h"

#include "engine/core/fs/fs.h"
#include "engine/core/text/strings.h"
#include "engine/saves/save_transfer.h"
#include "engine/settings/cli_options.h"
#include "psx/memcard/memcard.h"
#include "sdk/runtime/save_codec.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace runtime
{
namespace
{

constexpr std::size_t kMaxSaveTextBytes = 1024UZ * 1024UZ;

int FindAutoExportSlot(std::span<const std::uint8_t> card, const runtime::SaveSlotCodecApi& codec)
{
    int first_occupied = 0;
    for (int s = 1; std::cmp_less_equal(s, psx::kMemCardSlotCount); ++s)
    {
        if (!psx::IsMemCardSlotOccupied(card, s))
        {
            continue;
        }
        if (first_occupied == 0)
        {
            first_occupied = s;
        }
        if (codec.MatchesFilename(psx::ReadMemCardSlotFilename(card, s)))
        {
            return s;
        }
    }
    return first_occupied;
}

int ResolveExportSlot(std::span<const std::uint8_t> card, int requested_slot,
                      const runtime::SaveSlotCodecApi& codec)
{
    if (requested_slot == 0)
    {
        return FindAutoExportSlot(card, codec);
    }
    if (requested_slot < 1 || std::cmp_greater(requested_slot, psx::kMemCardSlotCount))
    {
        return 0;
    }
    return psx::IsMemCardSlotOccupied(card, requested_slot) ? requested_slot : 0;
}

std::optional<runtime::SaveFormat> ResolveFormat(const Options& options)
{
    const std::string explicit_fmt =
        core::string::LowerAscii(core::string::TrimAscii(options.save_format));
    if (explicit_fmt == "json")
    {
        return runtime::SaveFormat::JSON;
    }
    if (explicit_fmt == "toml")
    {
        return runtime::SaveFormat::TOML;
    }
    if (!explicit_fmt.empty())
    {
        return std::nullopt;
    }
    const std::string ext = core::string::LowerAscii(options.save_io.extension().string());
    return ext == ".json" ? runtime::SaveFormat::JSON : runtime::SaveFormat::TOML;
}

bool LoadOrFormatCard(const std::filesystem::path& mcr_path, std::vector<std::uint8_t>& card,
                      std::string& error_out)
{
    if (!core::fs::Exists(mcr_path))
    {
        psx::FormatBlankMemCard(card);
        return true;
    }
    const auto existing = core::fs::ReadFileBytes(mcr_path, &error_out, psx::kMemCardSize);
    if (!existing || !psx::IsMemCardImage(*existing))
    {
        if (error_out.empty())
        {
            error_out = "existing memory card image is not a valid 128 KB PS1 card";
        }
        return false;
    }
    card = *existing;
    return true;
}

ShareText TransferSave(const Options& options, const SaveShareTarget& target)
{
    if (options.save_cmd == "import")
    {
        auto input = options.save_io.string();
        if (input == "-")
        {
            input.clear();
            for (int c = std::getchar(); c != EOF && input.size() <= kMaxShareText;
                 c = std::getchar())
            {
                input.push_back(static_cast<char>(c));
            }
        }
        const auto data = ReadSavePaste(input);
        if (!data)
        {
            return std::unexpected(data.error());
        }
        return ImportSaveShare(target, *data);
    }
    auto result = ExportSaveShare(target);
    if (!result || (options.save_cmd == "export" && options.save_io == "-"))
    {
        return result;
    }
    if (options.save_cmd == "upload")
    {
        return UploadSavePaste(*result, options.save_io.string());
    }
    if (core::fs::Exists(options.save_io))
    {
        return std::unexpected("Choose a new output file");
    }
    std::string error;
    const auto bytes =
        std::span(reinterpret_cast<const std::uint8_t*>(result->data()), result->size());
    if (!core::fs::WriteFilePrivateAtomic(options.save_io, bytes, &error))
    {
        return std::unexpected(error);
    }
    return "Save exported";
}

int RunShareCommand(const Options& options, const SaveSlotCodecApi* codec, SaveShareKind kind)
{
    SaveShareTarget target{.kind = kind,
                           .paths = {options.save_mcr},
                           .slot = options.save_slot,
                           .fallback_name =
                               codec ? std::string(codec->DefaultSlotFilename()) : std::string{}};
    if (kind == SaveShareKind::Bundle)
    {
        target.paths = {options.save_mcr / "card1.mcr", options.save_mcr / "card2.mcr"};
    }
    const auto result = TransferSave(options, target);
    if (!result)
    {
        std::fprintf(stderr, "%s\n", result.error().c_str());
        return 1;
    }
    std::puts(result->c_str());
    return 0;
}

}

bool ExportMcrSlot(const runtime::SaveSlotCodecApi& codec, const std::filesystem::path& mcr_path,
                   const std::filesystem::path& out_path, int slot, runtime::SaveFormat format,
                   std::string& error_out)
{
    if (slot < 0 || std::cmp_greater(slot, psx::kMemCardSlotCount))
    {
        error_out = "save slot must be between 0 (auto) and 15";
        return false;
    }
    const auto card = core::fs::ReadFileBytes(mcr_path, &error_out, psx::kMemCardSize);
    if (!card || !psx::IsMemCardImage(*card))
    {
        if (error_out.empty())
        {
            error_out = "not a valid 128 KB PS1 memory card image";
        }
        return false;
    }
    const int target_slot = ResolveExportSlot(*card, slot, codec);
    if (target_slot == 0)
    {
        error_out = "no matching occupied save slot found in memory card";
        return false;
    }
    const std::size_t block_off = static_cast<std::size_t>(target_slot) * psx::kMemCardBlockSize;
    const auto block = std::span(*card).subspan(block_off, psx::kMemCardBlockSize);
    const std::string filename = psx::ReadMemCardSlotFilename(*card, target_slot);
    const std::string text = codec.ExportBlock(block, target_slot, filename, format);
    const std::span<const std::uint8_t> bytes(reinterpret_cast<const std::uint8_t*>(text.data()),
                                              text.size());
    return core::fs::WriteFileAtomic(out_path, bytes, &error_out);
}

bool ImportMcrSlot(const runtime::SaveSlotCodecApi& codec, const std::filesystem::path& mcr_path,
                   const std::filesystem::path& in_path, int slot, runtime::SaveFormat format,
                   std::string& error_out)
{
    if (slot < 0 || std::cmp_greater(slot, psx::kMemCardSlotCount))
    {
        error_out = "save slot must be between 0 (auto) and 15";
        return false;
    }
    const auto in_bytes = core::fs::ReadFileBytes(in_path, &error_out, kMaxSaveTextBytes);
    if (!in_bytes)
    {
        return false;
    }
    const std::string_view text(reinterpret_cast<const char*>(in_bytes->data()), in_bytes->size());
    std::vector<std::uint8_t> card;
    if (!LoadOrFormatCard(mcr_path, card, error_out))
    {
        return false;
    }
    std::vector<std::uint8_t> block(psx::kMemCardBlockSize, 0U);
    int target_slot = slot;
    std::string filename;
    if (!codec.ImportBlock(text, format, block, target_slot, filename, error_out))
    {
        return false;
    }
    if (target_slot < 1 || std::cmp_greater(target_slot, psx::kMemCardSlotCount))
    {
        error_out = "save slot must be between 1 and 15";
        return false;
    }
    if (!psx::CanWriteSingleBlockSlot(card, target_slot))
    {
        error_out = "target slot belongs to a multi-block save or reserved region";
        return false;
    }
    const std::size_t block_off = static_cast<std::size_t>(target_slot) * psx::kMemCardBlockSize;
    std::ranges::copy(block, card.begin() + static_cast<std::ptrdiff_t>(block_off));
    const std::string_view effective =
        filename.empty() ? codec.DefaultSlotFilename() : std::string_view(filename);
    psx::WriteMemCardSlotEntry(card, target_slot, effective);
    return core::fs::WriteFileAtomic(mcr_path, card, &error_out);
}

int RunSaveCli(const Options& options, const runtime::SaveSlotCodecApi* codec,
               const std::string& command)
{
    const std::string cmd = core::string::LowerAscii(options.save_cmd);
    if ((cmd != "export" && cmd != "import" && cmd != "upload") || options.save_mcr.empty() ||
        options.save_io.empty())
    {
        std::fprintf(stderr,
                     "Usage: %s --save-export|--save-import <mcr_path> <file_path> "
                     "[--slot N] [--format toml|json|card|cards|slot|state]\n",
                     command.c_str());
        return 2;
    }
    if (options.save_format == "slot")
    {
        return RunShareCommand(options, codec, SaveShareKind::Slot);
    }
    if (options.save_format == "card")
    {
        return RunShareCommand(options, codec, SaveShareKind::Card);
    }
    if (options.save_format == "cards")
    {
        return RunShareCommand(options, codec, SaveShareKind::Bundle);
    }
    if (options.save_format == "state")
    {
        return RunShareCommand(options, codec, SaveShareKind::State);
    }
    if (cmd == "upload")
    {
        std::fputs("Select --format card, cards, slot or state\n", stderr);
        return 2;
    }
    if (codec == nullptr)
    {
        std::fprintf(stderr, "save %s failed: no save slot codec registered\n", cmd.c_str());
        return 1;
    }
    const auto format = ResolveFormat(options);
    if (!format)
    {
        std::fprintf(stderr, "save %s failed: unsupported format \"%s\" (expected toml or json)\n",
                     cmd.c_str(), options.save_format.c_str());
        return 2;
    }
    std::string error;
    const bool ok = (cmd == "export") ? ExportMcrSlot(*codec, options.save_mcr, options.save_io,
                                                      options.save_slot, *format, error)
                                      : ImportMcrSlot(*codec, options.save_mcr, options.save_io,
                                                      options.save_slot, *format, error);
    if (!ok)
    {
        std::fprintf(stderr, "save %s failed: %s\n", cmd.c_str(), error.c_str());
        return 1;
    }
    std::printf("save %s succeeded: %s\n", cmd.c_str(),
                (cmd == "export" ? options.save_io : options.save_mcr).string().c_str());
    return 0;
}

}
