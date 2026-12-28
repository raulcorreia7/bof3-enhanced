#pragma once

#include "compat/psx/cdrom/disc.h"
#include "compat/psx/gpu/video.h"
#include "sdk/runtime/game.h"

namespace runtime::test
{
bool CheckContinuation(psx::IDiscSource& disc, const runtime::Game& game, psx::IVideo& video);
bool CheckSchedules(psx::IDiscSource& disc, const runtime::Game& game, psx::IVideo& video);
}
