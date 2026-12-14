#pragma once

#include "runtime/save_codec.h"
#include "runtime/settings/options.h"

#include <filesystem>
#include <string>

namespace engine
{

[[nodiscard]] bool ExportMcrSlot(const machine::ISaveSlotCodec& codec,
                                 const std::filesystem::path& mcr_path,
                                 const std::filesystem::path& out_path, int slot,
                                 machine::SaveFormat format, std::string& error_out);

[[nodiscard]] bool ImportMcrSlot(const machine::ISaveSlotCodec& codec,
                                 const std::filesystem::path& mcr_path,
                                 const std::filesystem::path& in_path, int slot,
                                 machine::SaveFormat format, std::string& error_out);

[[nodiscard]] int RunSaveCli(const Options& options, const machine::ISaveSlotCodec* codec,
                             const std::string& command);

} // namespace engine
