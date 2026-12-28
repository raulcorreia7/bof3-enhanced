#include "engine/platform/window/shared_library.h"

#include "engine/platform/os/os.h"
#include <SDL3/SDL_log.h>
#include <SDL3/SDL_messagebox.h>

#include <filesystem>
#include <string>
#include <string_view>

namespace platform
{

namespace detail
{

std::filesystem::path ResolveFallbackLibraryPath(const std::filesystem::path& path)
{
    // On Android, bare sonames may fail if SDL's loader skips the APK native library directory.
    // Fall back to resolving relative to this shared object's directory.
    if (path.has_parent_path())
    {
        return {};
    }
    const std::filesystem::path dir =
        core::os::ModuleDirectoryForAddress(reinterpret_cast<const void*>(&OpenSharedLibrary));
    return dir.empty() ? std::filesystem::path{} : (dir / path);
}

} // namespace detail

void ReportStartupError(std::string_view title, std::string_view message)
{
    const std::string title_str(title);
    const std::string message_str(message);
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "%s: %s",
                 title_str.empty() ? "enhanced" : title_str.c_str(), message_str.c_str());
    (void)SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title_str.c_str(), message_str.c_str(),
                                   nullptr);
}

} // namespace platform
