#pragma once

#include "console/cdrom/disc.h"

#include <filesystem>
#include <string>

namespace game
{
[[nodiscard]] bool ExportText(psx::IDiscSource& disc, psx::DiscCatalog catalog,
                              const std::filesystem::path& directory, std::string& report);
}
