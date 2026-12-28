/* SPDX-License-Identifier: MIT */
#ifndef CORE_MEMORY_H
#define CORE_MEMORY_H

#ifdef __cplusplus
  #include <cstddef>

namespace core::memory
{
int AbsInt(int x);
void* MemoryCopy(void* dst, const void* src, std::size_t n);
void* MemorySet(void* dst, int c, std::size_t n);
void* Zero(void* dst, std::size_t n);
int Compare(const void* a, const void* b, std::size_t n);
} // namespace core::memory

extern "C"
{
    void* CoreMemoryCopy(void* dst, const void* src, std::size_t n);
    void* CoreMemorySet(void* dst, int c, std::size_t n);
  #if defined(__GNUC__) || defined(__clang__)
    int CoreWriteFormatted(char* dst, const char* fmt, ...)
        __attribute__((__format__(__printf__, 2, 3)));
  #else
    int CoreWriteFormatted(char* dst, const char* fmt, ...);
  #endif
}
#else
  #include <stddef.h>

void* CoreMemoryCopy(void* dst, const void* src, size_t n);
void* CoreMemorySet(void* dst, int c, size_t n);
int CoreWriteFormatted(char* dst, const char* fmt, ...);
#endif

#endif
