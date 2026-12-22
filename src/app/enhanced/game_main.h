#pragma once

#include "console/cdrom/disc.h"

#include <filesystem>
#include <string>

namespace runtime
{
struct Game;
class GameModuleSlot;
}

namespace runtime
{

using TextExporter = bool (*)(psx::IDiscSource&, psx::DiscCatalog, const std::filesystem::path&,
                              std::string&);
int GameMain(int argc, char** argv, const runtime::Game& game, TextExporter export_text);
int GameMain(int argc, char** argv, runtime::GameModuleSlot& module_slot);

} // namespace runtime
