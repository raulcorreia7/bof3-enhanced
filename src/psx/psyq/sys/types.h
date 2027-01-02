/* SPDX-License-Identifier: MIT */
#ifndef PSYQ_SYS_TYPES_H
#define PSYQ_SYS_TYPES_H

#if defined(__ANDROID__) || defined(__MINGW32__)
  // Bionic and MinGW headers need their native file/stat types. Keep PsyQ u_long 32-bit.
  #define u_long psyq_host_u_long
  #include_next <sys/types.h>
  #undef u_long
#endif

#include "../_abi.h"

#include <stddef.h>
#include <stdint.h>

#ifndef _UCHAR_T
  #define _UCHAR_T
typedef uint8_t u_char;
#endif

#ifndef _USHORT_T
  #define _USHORT_T
typedef uint16_t u_short;
#endif

#ifndef _UINT_T
  #define _UINT_T
typedef uint32_t u_int;
#endif

#ifndef _ULONG_T
  #define _ULONG_T
typedef uint32_t u_long;
#endif

typedef uint8_t unchar;
typedef uint16_t ushort;
typedef uint32_t uint;
typedef uint32_t ulong;
typedef uint32_t sys_clock;

typedef struct _quad
{
    int32_t val[2];
} quad;

#endif
