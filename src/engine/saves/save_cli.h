#pragma once

#include "sdk/runtime/save_codec.h"

#include <filesystem>
#include <string>

namespace runtime
{
struct Options;

[[nodiscard]] bool ExportMcrSlot(const runtime::SaveSlotCodecApi& codec,
                                 const std::filesystem::path& mcr_path,
                                 const std::filesystem::path& out_path, int slot,
                                 runtime::SaveFormat format, std::string& error_out);

[[nodiscard]] bool ImportMcrSlot(const runtime::SaveSlotCodecApi& codec,
                                 const std::filesystem::path& mcr_path,
                                 const std::filesystem::path& in_path, int slot,
                                 runtime::SaveFormat format, std::string& error_out);

[[nodiscard]] int RunSaveCli(const Options& options, const runtime::SaveSlotCodecApi* codec,
                             const std::string& command);

} // namespace runtime
