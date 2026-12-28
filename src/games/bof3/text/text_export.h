#pragma once

#include "compat/psx/cdrom/disc.h"

#include <filesystem>
#include <string>

namespace bof3
{
[[nodiscard]] bool ExportText(psx::IDiscSource& disc, psx::DiscCatalog catalog,
                              const std::filesystem::path& directory, std::string& report);
}
