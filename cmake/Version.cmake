# Package version validation and display version resolution.

set(BOF3_PACKAGE_VERSION "" CACHE STRING "Optional release version for binaries and package names, including prerelease suffixes")
set(ENHANCED_DISPLAY_VERSION "${PROJECT_VERSION}")
if(NOT BOF3_PACKAGE_VERSION STREQUAL "")
    if(NOT BOF3_PACKAGE_VERSION MATCHES "^[0-9]+(\\.[0-9]+)+(-[A-Za-z0-9]+([.-][A-Za-z0-9]+)*)?$")
        message(FATAL_ERROR "Invalid BOF3_PACKAGE_VERSION: ${BOF3_PACKAGE_VERSION}")
    endif()
    set(ENHANCED_DISPLAY_VERSION "${BOF3_PACKAGE_VERSION}")
endif()
