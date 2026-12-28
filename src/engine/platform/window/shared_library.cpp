#include "engine/platform/window/shared_library.h"

#include "engine/core/fs/fs.h"
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_loadso.h>

#include <filesystem>
#include <string>

namespace platform
{

void* OpenSharedLibrary(const std::filesystem::path& path, std::string& error_out)
{
    error_out.clear();
    const std::string utf8 = core::fs::PathUTF8(path);
    SDL_SharedObject* handle = SDL_LoadObject(utf8.c_str());
    if (handle == nullptr)
    {
        const char* const err = SDL_GetError();
        error_out = err != nullptr && err[0] != '\0' ? err : "SDL_LoadObject failed";
        const std::filesystem::path fallback = detail::ResolveFallbackLibraryPath(path);
        if (!fallback.empty())
        {
            const std::string fallback_utf8 = core::fs::PathUTF8(fallback);
            handle = SDL_LoadObject(fallback_utf8.c_str());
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

} // namespace platform
