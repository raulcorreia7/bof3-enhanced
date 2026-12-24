/* SPDX-License-Identifier: MIT */
#include "base/memory.h"

#include <algorithm>
#include <array>
#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <cstring>

namespace
{
constexpr std::size_t kMaxFormattedLength = 128;

#if defined(__GNUC__) || defined(__clang__)
__attribute__((__format__(__printf__, 2, 0)))
#endif
int FormatToBuffer(char* dst, const char* fmt, va_list ap)
{
    std::array<char, kMaxFormattedLength + 1U> tmp{};
    const int n = std::vsnprintf(tmp.data(), tmp.size(), fmt, ap);
    if (n < 0)
    {
        dst[0] = '\0';
        return -1;
    }
    const std::size_t out = std::min(static_cast<std::size_t>(n), kMaxFormattedLength);
    std::memcpy(dst, tmp.data(), out);
    dst[out] = '\0';
    return static_cast<int>(out);
}
} // namespace

namespace core
{
int AbsInt(int x)
{
    const auto ux = static_cast<unsigned>(x);
    return static_cast<int>(x < 0 ? 0U - ux : ux);
}

void* MemoryCopy(void* dst, const void* src, std::size_t n)
{
    if (dst == nullptr || src == nullptr || n == 0)
    {
        return dst;
    }
    return std::memmove(dst, src, n);
}

void* MemoryMove(void* dst, const void* src, std::size_t n)
{
    if (dst == nullptr || src == nullptr || n == 0)
    {
        return dst;
    }
    return std::memmove(dst, src, n);
}

void* MemorySet(void* dst, int c, std::size_t n)
{
    if (dst == nullptr || n == 0)
    {
        return dst;
    }
    return std::memset(dst, c, n);
}

std::size_t StringLength(const char* s)
{
    return s != nullptr ? std::strlen(s) : 0;
}

char* StringCopy(char* dst, const char* src)
{
    if (dst == nullptr || src == nullptr)
    {
        return dst;
    }
    const std::size_t len = std::strlen(src);
    std::memcpy(dst, src, len + 1U);
    return dst;
}

char* StringCopyN(char* dst, const char* src, std::size_t n)
{
    if (dst == nullptr || src == nullptr || n == 0)
    {
        return dst;
    }
    return std::strncpy(dst, src, n);
}

char* StringAppend(char* dst, const char* src)
{
    if (dst == nullptr || src == nullptr)
    {
        return dst;
    }
    const std::size_t dst_len = std::strlen(dst);
    const std::size_t src_len = std::strlen(src);
    std::memcpy(dst + dst_len, src, src_len + 1U);
    return dst;
}

int StringCompare(const char* a, const char* b)
{
    return std::strcmp(a != nullptr ? a : "", b != nullptr ? b : "");
}

int StringCompareN(const char* a, const char* b, std::size_t n)
{
    if (n == 0)
    {
        return 0;
    }
    return std::strncmp(a != nullptr ? a : "", b != nullptr ? b : "", n);
}

} // namespace core

extern "C" int CoreWriteFormatted(char* dst, const char* fmt, ...)
{
    if (dst == nullptr || fmt == nullptr)
    {
        if (dst != nullptr)
        {
            dst[0] = '\0';
        }
        return -1;
    }
    va_list ap;
    va_start(ap, fmt);
    const int result = FormatToBuffer(dst, fmt, ap);
    va_end(ap);
    return result;
}

extern "C" void* CoreMemoryCopy(void* dst, const void* src, std::size_t n)
{
    return core::MemoryCopy(dst, src, n);
}

extern "C" void* CoreMemoryMove(void* dst, const void* src, std::size_t n)
{
    return core::MemoryMove(dst, src, n);
}

extern "C" void* CoreMemorySet(void* dst, int c, std::size_t n)
{
    return core::MemorySet(dst, c, n);
}
