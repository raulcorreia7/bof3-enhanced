/* SPDX-License-Identifier: MIT */
#ifndef PSYQ_STDIO_H
#define PSYQ_STDIO_H

#if defined(_MSC_VER) && !defined(__clang__)
  #include <../ucrt/stdio.h>
#else
  #include_next <stdio.h>
#endif

#if defined(__ANDROID__) && defined(BOF3_PORT) && !defined(__cplusplus)
  // The game uses two-argument sprintf for preformatted labels. Pass labels as
  // data while leaving real format calls and Bionic's fortified checks intact.
  #define PSYQ_COPY_LABEL(dest, text) sprintf((char*)(dest), "%s", (const char*)(text))
  #define PSYQ_FORMAT_SELECT(fn, ...) fn
  #define sprintf(dest, format, ...)                                                               \
      PSYQ_FORMAT_SELECT(__VA_OPT__(sprintf, ) PSYQ_COPY_LABEL)(dest,                              \
                                                                format __VA_OPT__(, ) __VA_ARGS__)
#endif

#endif
