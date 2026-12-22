#pragma once

#include "console/cdrom/disc.h"

#include <filesystem>
#include <string>

namespace machine
{
struct Game;
class GameModuleSlot;
}

namespace engine
{

using TextExporter = bool (*)(psx::IDiscSource&, psx::DiscCatalog, const std::filesystem::path&,
                              std::string&);
int GameMain(int argc, char** argv, const machine::Game& game, TextExporter export_text);
int GameMain(int argc, char** argv, machine::GameModuleSlot& module_slot);

} // namespace engine
