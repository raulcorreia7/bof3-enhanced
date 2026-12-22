#include "platform/classic/window/shared_library.h"

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_loadso.h>

#include <filesystem>
#include <string>

namespace classic_host
{

void* OpenSharedLibrary(const std::filesystem::path& path, std::string& error_out)
{
    error_out.clear();
    const std::u8string u8 = path.u8string();
    const std::string utf8(reinterpret_cast<const char*>(u8.data()), u8.size());
    SDL_SharedObject* const handle = SDL_LoadObject(utf8.c_str());
    if (handle == nullptr)
    {
        const char* const err = SDL_GetError();
        error_out = err != nullptr && err[0] != '\0' ? err : "SDL_LoadObject failed";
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

}
