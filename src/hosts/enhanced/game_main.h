#pragma once

#include "sdk/runtime/game_module.h"

namespace runtime
{
struct Game;
class GameModuleSlot;

using TextExporter = GameTextExporter;
int GameMain(int argc, char** argv, const runtime::Game& game, TextExporter export_text);
int GameMain(int argc, char** argv, runtime::GameModuleSlot& module_slot);

} // namespace runtime
