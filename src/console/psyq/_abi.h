/* SPDX-License-Identifier: MIT */
#ifndef PSYQ_ABI_H
#define PSYQ_ABI_H

#include "_backend.h"

#include <stddef.h>
#include <stdint.h>

typedef long psx_long_t;
typedef unsigned long psx_ulong_t;
typedef uintptr_t psyq_ulong_t;
typedef uintptr_t psx_uptr;
typedef intptr_t psx_sptr;
#if defined(__GNUC__) || defined(__clang__)
typedef uint64_t psyq_ot_tag_t __attribute__((__aligned__(4)));
#else
typedef uint64_t psyq_ot_tag_t;
#endif

#if defined(__cplusplus)
  #define PSYQ_ASSERT_SIZE(name, type, expected)                                                   \
      static_assert(sizeof(type) == (expected), #name " must match PS1 ABI size")
  #define PSYQ_EXTERN_C_BEGIN                                                                      \
      extern "C"                                                                                   \
      {
  #define PSYQ_EXTERN_C_END }
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
  #define PSYQ_ASSERT_SIZE(name, type, expected)                                                   \
      _Static_assert(sizeof(type) == (expected), #name " must match PS1 ABI size")
  #define PSYQ_EXTERN_C_BEGIN
  #define PSYQ_EXTERN_C_END
#else
  #define PSYQ_ASSERT_JOIN2(a, b) a##b
  #define PSYQ_ASSERT_JOIN(a, b) PSYQ_ASSERT_JOIN2(a, b)
  #define PSYQ_ASSERT_SIZE(name, type, expected)                                                   \
      typedef char PSYQ_ASSERT_JOIN(psyq_size_, name)[(sizeof(type) == (expected)) ? 1 : -1]
  #define PSYQ_EXTERN_C_BEGIN
  #define PSYQ_EXTERN_C_END
#endif

#ifdef _WIN32
typedef int psx_io_read_fd_t;
typedef unsigned int psx_io_read_count_t;
typedef int psx_io_read_ret_t;
typedef const void* psx_io_write_buf_t;
typedef unsigned int psx_io_write_count_t;
  #define PSYQ_OPEN_EXTRA_ARGS , ...
#else
typedef psx_long_t psx_io_read_fd_t;
typedef psx_long_t psx_io_read_count_t;
typedef psx_long_t psx_io_read_ret_t;
typedef char* psx_io_write_buf_t;
typedef int psx_io_write_count_t;
  #define PSYQ_OPEN_EXTRA_ARGS
#endif

#define PSYQ_DECLARE_FILE_IO_FUNCS()                                                               \
    int PsxBackend_Open(const char* devname, int flag PSYQ_OPEN_EXTRA_ARGS);                       \
    psx_io_read_ret_t PsxBackend_Read(psx_io_read_fd_t fd, void* buf, psx_io_read_count_t n);      \
    int PsxBackend_Write(int fd, psx_io_write_buf_t buf, psx_io_write_count_t n);                  \
    int PsxBackend_Close(int fd);                                                                  \
    psx_ulong_t PsxBackend_Lseek(int fd, unsigned int offset, int flag)

#endif
