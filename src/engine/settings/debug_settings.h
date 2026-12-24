#pragma once

#include <string>

namespace runtime
{

struct DebugSettings
{
    std::string log_level{};
    std::string log_channels{};
    bool debug_vram = false;
    bool debug_noclip = false;
    bool developer_mode = false;
};

} // namespace runtime
