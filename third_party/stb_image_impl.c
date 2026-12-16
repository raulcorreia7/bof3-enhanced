#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_ONLY_PNG
#include <stb_image.h>

int EngineStbiInfoFromMemory(const unsigned char* buffer, int len, int* x, int* y, int* comp)
{
    return stbi_info_from_memory(buffer, len, x, y, comp);
}

unsigned char* EngineStbiLoadFromMemory(const unsigned char* buffer, int len, int* x, int* y,
                                        int* comp, int req_comp)
{
    return stbi_load_from_memory(buffer, len, x, y, comp, req_comp);
}

void EngineStbiImageFree(void* retval_from_stbi_load)
{
    stbi_image_free(retval_from_stbi_load);
}
