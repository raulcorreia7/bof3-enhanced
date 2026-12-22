#pragma once

namespace runtime
{
struct Game;
}

namespace runtime
{

struct Options;

[[nodiscard]] int RunDoctor(const Options& options, const runtime::Game& game);

}
