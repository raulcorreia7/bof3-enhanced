#pragma once

#include "model.h"

#include <string>

namespace balance_sim
{

bool WriteSweepReports(const SweepResults& results, const CliOptions& options, std::string& error);

} // namespace balance_sim
