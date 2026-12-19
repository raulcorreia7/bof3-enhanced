#include "platform/window/update_process.h"

#include "base/os.h"

#include <filesystem>
#include <string>
#include <vector>

namespace frontend
{

bool RelaunchDetached(const std::filesystem::path& executable, const std::vector<std::string>& args,
                      std::string* error_out)
{
    return core::RelaunchProcessDetached(executable, args, error_out);
}

bool ScheduleWindowsSelfUpdate(const std::filesystem::path& install_dir,
                               const std::filesystem::path& new_dir,
                               const std::filesystem::path& backup_dir,
                               const std::filesystem::path& executable,
                               const std::vector<std::string>& args, std::string* error_out)
{
    return core::ScheduleReplacementDirectorySwap(install_dir, new_dir, backup_dir, executable,
                                                  args, error_out);
}

} // namespace frontend
