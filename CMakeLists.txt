cmake_minimum_required(VERSION 3.20)
project(sturmovik C)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(STURMOVIK_WERROR "Treat compiler warnings in src/ as errors (CI)" OFF)
option(STURMOVIK_STATIC_SDL "Link SDL3 statically (release packages)" OFF)

find_package(SDL3 REQUIRED CONFIG)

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
    src/platform_sdl.c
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
if(STURMOVIK_STATIC_SDL)
    target_link_libraries(sturmovik PRIVATE SDL3::SDL3-static m)
else()
    target_link_libraries(sturmovik PRIVATE SDL3::SDL3 m)
endif()
install(TARGETS sturmovik RUNTIME DESTINATION .)
set_source_files_properties(third_party/nuked-opl3/opl3.c PROPERTIES COMPILE_OPTIONS "-w")
