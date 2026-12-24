#pragma once

#include "model.h"

#include <string>

namespace balance_sim
{

bool LoadBalanceConfig(const std::string& path, BalanceConfig& out, std::string& error);

} // namespace balance_sim
