#pragma once

#include "model.h"

namespace balance_sim
{

SweepResults RunBalanceSweep(const BalanceConfig& config, const CliOptions& options);

} // namespace balance_sim
