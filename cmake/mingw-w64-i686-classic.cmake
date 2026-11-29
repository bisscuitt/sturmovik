# Cross-compile the classic Windows build (Windows 98 SE / ME / 2000 / XP and later, 32-bit x86)
# with an msvcrt-based i686 MinGW-w64:
#   cmake -S . -B build/win98 -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64-i686-classic.cmake \
#         -DSTURMOVIK_BACKEND=win32 [-DMINGW_ROOT=DIR]
# The default compiler is Debian/Ubuntu's GCC mingw-w64 (apt install gcc-mingw-w64-i686-win32,
# or tools/get-classic-toolchain.sh unpacks it without root): its runtime libraries (libmingwex,
# libgcc) are built for i686 with the x87, and it links against msvcrt.dll. MINGW_ROOT (or the
# environment variable) is the directory holding bin/i686-w64-mingw32-gcc[-win32]; without it the
# compiler is looked up on PATH.
# -DMINGW_CC=clang uses llvm-mingw's msvcrt variant instead, but its prebuilt libmingwex (printf,
# strtod, pow, sin...) and compiler-rt are compiled for a Pentium 4 and contain SSE2 code, so the
# result needs SSE2; tools/check-imports.sh reports that.
#
# Target: a Pentium II class CPU with x87 floating point (no SSE / SSE2), PE subsystem and OS
# version 4.0 (Windows 95 / NT 4 and later load it), the mingw-w64 printf family (C99 formats;
# msvcrt.dll 6.x of Windows 98 lacks %zu / %lld).
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR i686)
set(MINGW_TRIPLE i686-w64-mingw32)

if(NOT MINGW_ROOT AND DEFINED ENV{MINGW_ROOT})
    set(MINGW_ROOT "$ENV{MINGW_ROOT}")
endif()
if(NOT MINGW_CC)
    set(MINGW_CC gcc)
endif()
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES MINGW_ROOT MINGW_CC)

if(MINGW_ROOT)
    set(_mingw_bin "${MINGW_ROOT}/bin/")
else()
    set(_mingw_bin "")
endif()
if(MINGW_CC STREQUAL "gcc")
    # Debian installs the compiler as -gcc-win32 / -gcc-posix with -gcc an alternatives link
    foreach(_n gcc gcc-win32 gcc-posix)
        if(MINGW_ROOT AND EXISTS "${_mingw_bin}${MINGW_TRIPLE}-${_n}")
            set(CMAKE_C_COMPILER "${_mingw_bin}${MINGW_TRIPLE}-${_n}")
            break()
        elseif(NOT MINGW_ROOT)
            find_program(_classic_cc "${MINGW_TRIPLE}-${_n}")
            if(_classic_cc)
                set(CMAKE_C_COMPILER "${_classic_cc}")
                break()
            endif()
        endif()
    endforeach()
    if(NOT CMAKE_C_COMPILER)
        set(CMAKE_C_COMPILER "${_mingw_bin}${MINGW_TRIPLE}-gcc")
    endif()
else()
    set(CMAKE_C_COMPILER "${_mingw_bin}${MINGW_TRIPLE}-clang")
endif()
set(CMAKE_RC_COMPILER "${_mingw_bin}${MINGW_TRIPLE}-windres")
if(MINGW_CC STREQUAL "gcc")
    # windres runs "<triple>-gcc -E"; with only -gcc-win32 installed, name the preprocessor
    set(CMAKE_RC_FLAGS_INIT "--preprocessor=${CMAKE_C_COMPILER} --preprocessor-arg=-E --preprocessor-arg=-xc --preprocessor-arg=-DRC_INVOKED")
endif()

# (clang's i686 default CPU is pentium4, i.e. SSE2): a Pentium II and the x87
set(CMAKE_C_FLAGS_INIT "-march=pentium2 -mtune=pentium2 -mno-sse -mno-sse2 -mfpmath=387 -D__USE_MINGW_ANSI_STDIO=1")
set(_classic_link "-Wl,--major-subsystem-version,4 -Wl,--minor-subsystem-version,0 -Wl,--major-os-version,4 -Wl,--minor-os-version,0")
set(CMAKE_EXE_LINKER_FLAGS_INIT "${_classic_link}")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "${_classic_link}")

if(MINGW_ROOT)
    list(APPEND CMAKE_FIND_ROOT_PATH "${MINGW_ROOT}/${MINGW_TRIPLE}")
endif()
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE BOTH)
