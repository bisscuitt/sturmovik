# Cross-compile for Windows x86_64 (MinGW-w64), e.g. with llvm-mingw (UCRT):
#   cmake -S . -B build/win64 -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64-x86_64.cmake \
#         -DMINGW_ROOT=/path/to/llvm-mingw-<ver>-ucrt-ubuntu-22.04-x86_64 ...
# MINGW_ROOT (or the environment variable of that name) is the toolchain directory holding
# bin/x86_64-w64-mingw32-*; without it the compilers are looked up on PATH. A GCC-based
# mingw-w64 (x86_64-w64-mingw32-gcc) works too: -DMINGW_CC=gcc.
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(MINGW_TRIPLE x86_64-w64-mingw32)

if(NOT MINGW_ROOT AND DEFINED ENV{MINGW_ROOT})
    set(MINGW_ROOT "$ENV{MINGW_ROOT}")
endif()
if(NOT MINGW_CC)
    set(MINGW_CC clang)
endif()
# try_compile projects (and SDL's checks) inherit these
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES MINGW_ROOT MINGW_CC)

if(MINGW_ROOT)
    set(_mingw_bin "${MINGW_ROOT}/bin/")
else()
    set(_mingw_bin "")
endif()
if(MINGW_CC STREQUAL "gcc")
    set(CMAKE_C_COMPILER "${_mingw_bin}${MINGW_TRIPLE}-gcc")
    set(CMAKE_CXX_COMPILER "${_mingw_bin}${MINGW_TRIPLE}-g++")
else()
    set(CMAKE_C_COMPILER "${_mingw_bin}${MINGW_TRIPLE}-clang")
    set(CMAKE_CXX_COMPILER "${_mingw_bin}${MINGW_TRIPLE}-clang++")
endif()
set(CMAKE_RC_COMPILER "${_mingw_bin}${MINGW_TRIPLE}-windres")

# headers and libraries from the toolchain's sysroot and CMAKE_PREFIX_PATH only, never the host's
if(MINGW_ROOT)
    list(APPEND CMAKE_FIND_ROOT_PATH "${MINGW_ROOT}/${MINGW_TRIPLE}")
endif()
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
# packages (SDL3): CMAKE_PREFIX_PATH as given (BOTH, so an absolute prefix is not re-rooted)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE BOTH)
