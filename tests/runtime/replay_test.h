#pragma once

#include "console/cdrom/disc.h"
#include "console/gpu/video.h"

#include "runtime/game.h"

namespace runtime::test
{
bool CheckContinuation(psx::IDiscSource& disc, const runtime::Game& game, psx::IVideo& video);
bool CheckSchedules(psx::IDiscSource& disc, const runtime::Game& game, psx::IVideo& video);
}
