cmake_minimum_required(VERSION 3.20)
project(sturmovik C)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(STURMOVIK_WERROR "Treat compiler warnings in src/ as errors (CI)" OFF)
option(STURMOVIK_STATIC_SDL "Link SDL3 statically (release packages)" OFF)
option(STURMOVIK_WIN_CONSOLE "Windows: console program (default: GUI program that attaches to the console it was started from)" OFF)
# platform backend: sdl (SDL3, every system; the default) or win32 (plain Win32 for Windows 98 SE /
# XP and later, no SDL: src/platform_win32.c; build it with cmake/mingw-w64-i686-classic.cmake)
set(STURMOVIK_BACKEND "sdl" CACHE STRING "Platform backend: sdl or win32")
set_property(CACHE STURMOVIK_BACKEND PROPERTY STRINGS sdl win32)
if(NOT STURMOVIK_BACKEND MATCHES "^(sdl|win32)$")
    message(FATAL_ERROR "STURMOVIK_BACKEND must be sdl or win32")
endif()
if(STURMOVIK_BACKEND STREQUAL "win32" AND NOT WIN32)
    message(FATAL_ERROR "STURMOVIK_BACKEND=win32 needs a Windows target (cmake/mingw-w64-i686-classic.cmake)")
endif()

if(STURMOVIK_BACKEND STREQUAL "sdl")
    find_package(SDL3 REQUIRED CONFIG)
endif()

add_executable(sturmovik
    src/main.c
    src/ealib.c
    src/pic.c
    src/font.c
    src/screens.c
    src/title.c
    src/gfx.c
    src/text.c
    src/input.c
    src/settings.c
    src/controls.c
    src/savetext.c
    src/rng.c
    src/career.c
    src/frontend.c
    src/mission.c
    src/platform_os.c
    src/exe.c
    src/world.c
    src/model.c
    src/fixmath.c
    src/raster.c
    src/render.c
    src/render_obj.c
    src/render_hd.c
    src/modern.c
    src/view.c
    src/overlay.c
    src/missiontool.c
    src/fm.c
    src/geom.c
    src/weapons.c
    src/damage.c
    src/game.c
    src/help.c
    src/hud.c
    src/cockpit.c
    src/collide.c
    src/ai.c
    src/aimath.c
    src/ai_ext.c
    src/menu.c
    src/x86.c
    src/sound.c
    src/soundtool.c
    third_party/nuked-opl3/opl3.c
)
target_compile_options(sturmovik PRIVATE -Wall -Wextra -Wno-unused-parameter)
if(STURMOVIK_WERROR)
    target_compile_options(sturmovik PRIVATE -Werror)
endif()
if(STURMOVIK_BACKEND STREQUAL "win32")
    target_sources(sturmovik PRIVATE src/platform_win32.c src/hwsound_win32.c src/crt_classic.c)
    # no SDL headers (sdl_keys.h has the key codes); ANSI APIs of Windows 98 / NT 4
    target_compile_definitions(sturmovik PRIVATE STURMOVIK_NO_SDL STURMOVIK_CLASSIC_WIN
        _WIN32_WINNT=0x0400 WINVER=0x0400 _WIN32_IE=0x0400)
    target_link_libraries(sturmovik PRIVATE winmm gdi32 user32 m)
    enable_language(RC)
    target_sources(sturmovik PRIVATE packaging/windows-classic/sturmovik.rc)
    if(NOT STURMOVIK_WIN_CONSOLE)
        set_target_properties(sturmovik PROPERTIES WIN32_EXECUTABLE ON)
    endif()
    # the runtime of the toolchain (compiler-rt / libgcc) linked in; msvcrt.dll is the system's
    target_link_options(sturmovik PRIVATE -static)
elseif(STURMOVIK_STATIC_SDL)
    target_sources(sturmovik PRIVATE src/platform_sdl.c)
    target_link_libraries(sturmovik PRIVATE SDL3::SDL3-static m)
else()
    target_sources(sturmovik PRIVATE src/platform_sdl.c)
    target_link_libraries(sturmovik PRIVATE SDL3::SDL3 m)
endif()
if(WIN32 AND STURMOVIK_BACKEND STREQUAL "sdl")
    enable_language(RC)
    # manifest: UTF-8 code page (file names, argv, getenv), Windows 10/11, no virtualisation
    target_sources(sturmovik PRIVATE packaging/windows/sturmovik.rc)
    if(NOT STURMOVIK_WIN_CONSOLE)
        set_target_properties(sturmovik PROPERTIES WIN32_EXECUTABLE ON)
    endif()
    if(STURMOVIK_STATIC_SDL)
        # no DLLs besides the system's: the toolchain's runtime (libunwind/libc++ that SDL's few
        # C++ files need, winpthreads) is linked in too
        target_link_options(sturmovik PRIVATE -static)
    endif()
endif()
install(TARGETS sturmovik RUNTIME DESTINATION .)
set_source_files_properties(third_party/nuked-opl3/opl3.c PROPERTIES COMPILE_OPTIONS "-w")
