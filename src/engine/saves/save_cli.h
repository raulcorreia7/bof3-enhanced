#pragma once

#include "engine/settings/options.h"
#include "runtime/save_codec.h"

#include <filesystem>
#include <string>

namespace runtime
{

[[nodiscard]] bool ExportMcrSlot(const runtime::ISaveSlotCodec& codec,
                                 const std::filesystem::path& mcr_path,
                                 const std::filesystem::path& out_path, int slot,
                                 runtime::SaveFormat format, std::string& error_out);

[[nodiscard]] bool ImportMcrSlot(const runtime::ISaveSlotCodec& codec,
                                 const std::filesystem::path& mcr_path,
                                 const std::filesystem::path& in_path, int slot,
                                 runtime::SaveFormat format, std::string& error_out);

[[nodiscard]] int RunSaveCli(const Options& options, const runtime::ISaveSlotCodec* codec,
                             const std::string& command);

} // namespace runtime
