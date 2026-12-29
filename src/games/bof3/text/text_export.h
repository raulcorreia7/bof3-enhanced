#pragma once

#include "compat/psx/cdrom/disc.h"
#include "sdk/runtime/module_abi.h"

#include <filesystem>
#include <string>

namespace bof3
{
[[nodiscard]] bool ExportText(psx::IDiscSource& disc, psx::DiscCatalog catalog,
                              const std::filesystem::path& directory, std::string& report);
[[nodiscard]] bool ExportTextAbi(psx::IDiscSource* disc, const psx::DiscCatalog* catalog,
                                 const char* output_dir_utf8,
                                 runtime::AbiBufferSink report_out) noexcept;
}
