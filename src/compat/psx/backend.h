#pragma once

// Provider headers for the PsyQ backend. With psx/psyq/_backend.h this is the only
// port file that names the provider.
// IWYU pragma: begin_exports
#include "compat/psx/psyq/_backend.h"
#include <psyz/audio.h>
#include <psyz/input.h>
#include <psyz/spu.h>
#include <psyz/system.h>
#include <psyz/video.h>
// psyz/system.h defines lowercase POSIX file I/O macros that collide with C++ standard library
// member names (such as std::basic_ostream::write in libstdc++). Port code uses PsxBackend_*.
#undef open
#undef close
#undef lseek
#undef read
#undef write
#undef ioctl
#undef undelete
#undef _get_errno
// IWYU pragma: end_exports
