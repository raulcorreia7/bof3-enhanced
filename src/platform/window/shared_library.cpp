#include "platform/window/shared_library.h"

#include "base/fs/fs.h"
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_loadso.h>
#include <SDL3/SDL_log.h>
#ifdef ENHANCED_ANDROID_APP
  #include <SDL3/SDL_messagebox.h>
#endif

#include <filesystem>
#include <string>
#include <string_view>
#if defined(__ANDROID__)
  #include <dlfcn.h>
#endif

namespace platform
{

void* OpenSharedLibrary(const std::filesystem::path& path, std::string& error_out)
{
    error_out.clear();
    const std::string utf8 = core::PathUTF8(path);
    SDL_SharedObject* handle = SDL_LoadObject(utf8.c_str());
    if (handle == nullptr)
    {
        const char* const err = SDL_GetError();
        error_out = err != nullptr && err[0] != '\0' ? err : "SDL_LoadObject failed";
#if defined(__ANDROID__)
        // On Android, bare sonames may fail if SDL's loader skips the APK native library directory.
        // Fall back to resolving relative to this shared object's directory via dladdr.
        if (!path.has_parent_path())
        {
            Dl_info info{};
            if (dladdr(reinterpret_cast<const void*>(&OpenSharedLibrary), &info) != 0 &&
                info.dli_fname != nullptr)
            {
                const std::filesystem::path sibling =
                    std::filesystem::path(info.dli_fname).parent_path() / path;
                const std::string sibling_utf8 = core::PathUTF8(sibling);
                handle = SDL_LoadObject(sibling_utf8.c_str());
                if (handle != nullptr)
                {
                    error_out.clear();
                }
                else
                {
                    const char* const fallback_err = SDL_GetError();
                    if (fallback_err != nullptr && fallback_err[0] != '\0')
                    {
                        error_out += "; fallback failed: ";
                        error_out += fallback_err;
                    }
                }
            }
        }
#endif
    }
    return handle;
}

SharedFunction FindSharedLibraryFunction(void* handle, const char* symbol_name,
                                         std::string& error_out)
{
    error_out.clear();
    if (handle == nullptr || symbol_name == nullptr || symbol_name[0] == '\0')
    {
        error_out = "invalid shared library handle or symbol name";
        return nullptr;
    }
    const SDL_FunctionPointer fn =
        SDL_LoadFunction(static_cast<SDL_SharedObject*>(handle), symbol_name);
    if (fn == nullptr)
    {
        const char* const err = SDL_GetError();
        error_out = err != nullptr && err[0] != '\0' ? err : "SDL_LoadFunction failed";
    }
    return fn;
}

void CloseSharedLibrary(void* handle) noexcept
{
    if (handle != nullptr)
    {
        SDL_UnloadObject(static_cast<SDL_SharedObject*>(handle));
    }
}

void ReportStartupError(std::string_view title, std::string_view message)
{
    const std::string title_str(title);
    const std::string message_str(message);
    SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "bof3-enhanced: %s", message_str.c_str());
#ifdef ENHANCED_ANDROID_APP
    (void)SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title_str.c_str(), message_str.c_str(),
                                   nullptr);
#else
    (void)title_str;
#endif
}

}
