cmake_minimum_required(VERSION 3.16)
project(SuperMarioKartSNESRecomp C CXX)
set(CMAKE_C_STANDARD 11)

set(SNESRECOMP_ROOT "${CMAKE_SOURCE_DIR}/snesrecomp" CACHE PATH
    "Path to the snesrecomp checkout used by this game")
set(RECOMP_UI_ROOT "${CMAKE_SOURCE_DIR}/recomp-ui" CACHE PATH
    "Path to the recomp-ui checkout used by this game")
set(SNESRECOMP_SDL_BACKEND "SDL3" CACHE STRING
    "Desktop SDL backend (SDL3 or SDL2)")
set(SNESRECOMP_ENABLE_MODS ON CACHE BOOL
    "Enable Super Mario Kart's built-in mod catalog" FORCE)

# Release version stamp: configure with -DSNESRECOMP_BUILD_VERSION=<ver>.
# Unset (local builds) the define is omitted and the host defaults to "dev".
# NOTE: quote it when configuring - PowerShell rewrites an unquoted
# -DSNESRECOMP_BUILD_VERSION=0.1.0 into "0".
set(SNESRECOMP_BUILD_VERSION "" CACHE STRING
    "Release version stamp baked into crash reports (empty = dev)")
include(${SNESRECOMP_ROOT}/runner/runner.cmake)
include(${RECOMP_UI_ROOT}/recomp_ui.cmake)

include(CTest)
if(BUILD_TESTING)
    add_executable(smk_display_test
        tests/smk_display_test.c
        src/smk_display.c)
    target_include_directories(smk_display_test PRIVATE src)
    add_test(NAME smk_display_geometry
        COMMAND $<TARGET_FILE:smk_display_test>)
endif()

set(SMK_GEN_DIR "${CMAKE_SOURCE_DIR}/src/gen" CACHE PATH
    "Directory containing private generated Super Mario Kart C sources")
file(GLOB SMK_GEN_SOURCES CONFIGURE_DEPENDS
    ${SMK_GEN_DIR}/*.c)
if(NOT SMK_GEN_SOURCES)
    message(FATAL_ERROR
        "${SMK_GEN_DIR} is empty - stage verified smk.sfc and run "
        "`bash tools/regen.sh` before building.")
endif()

list(REMOVE_ITEM SNESRECOMP_RUNNER_SOURCES
    "${SNESRECOMP_ROOT}/runner/src/keybinds.c"
    "${SNESRECOMP_ROOT}/runner/src/host_report.c")

# The headless host keeps its own host_report stubs: it links no SDL, and
# host_report.c includes desktop/sdl_compat.h.
add_executable(SuperMarioKartSNESRecompHeadless
    ${SNESRECOMP_RUNNER_SOURCES}
    ${SMK_GEN_SOURCES}
    src/headless_host.c
    src/headless_main.c
    src/smk_runtime.c
)

# The desktop host takes the REAL host_report.c: it owns the always-on
# breadcrumb ring, the crash minidump writer and the build-version stamp that
# every other SNES recomp ships. Replacing it with do-nothing stubs in
# sdl_main.c meant no crash reports at all - and, because the stub was inlined
# at -O3, the version string was dropped from the binary entirely.
add_executable(SuperMarioKartSNESRecomp
    ${SNESRECOMP_RUNNER_SOURCES}
    "${SNESRECOMP_ROOT}/runner/src/host_report.c"
    ${SMK_GEN_SOURCES}
    src/mods/smk_viewport_plugin.c
    src/sdl_main.c
    src/smk_display.c
    src/smk_runtime.c
)

function(configure_smk_target target)
    target_include_directories(${target} PRIVATE
        ${CMAKE_SOURCE_DIR}
        ${CMAKE_SOURCE_DIR}/src
        ${CMAKE_SOURCE_DIR}/recomp
        ${SNESRECOMP_RUNNER_INCLUDE_DIRS}
    )
    target_compile_definitions(${target} PRIVATE
        SMW_DISABLE_LM=1
        SYSTEM_VOLUME_MIXER_AVAILABLE=0
        SNESRECOMP_TRACE=$<BOOL:${SNESRECOMP_ENABLE_TRACE}>
        SNESRECOMP_REVERSE_DEBUG=0
    )
    if(NOT MSVC)
        target_compile_options(${target} PRIVATE
            $<$<COMPILE_LANGUAGE:C>:-w;-Wno-implicit-function-declaration>)
    endif()
    target_link_libraries(${target} PRIVATE ${SNESRECOMP_RUNNER_LIBRARIES})
    if(NOT MSVC)
        target_link_libraries(${target} PRIVATE m)
    endif()
endfunction()

configure_smk_target(SuperMarioKartSNESRecompHeadless)
configure_smk_target(SuperMarioKartSNESRecomp)
# Hosts include "desktop/sdl_compat.h" rather than <SDL.h> so both majors build.
snesrecomp_target_sdl(SuperMarioKartSNESRecomp)
recomp_target_launcher_ui(SuperMarioKartSNESRecomp CONSOLE snes)

if(SNESRECOMP_BUILD_VERSION)
    target_compile_definitions(SuperMarioKartSNESRecomp PRIVATE
        SNESRECOMP_BUILD_VERSION="${SNESRECOMP_BUILD_VERSION}")
endif()

set(SMK_PRELOADED_MODS "${CMAKE_CURRENT_SOURCE_DIR}/mods/preloaded")
if(EXISTS "${SMK_PRELOADED_MODS}/packages")
    add_custom_command(TARGET SuperMarioKartSNESRecomp POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${SMK_PRELOADED_MODS}"
            "$<TARGET_FILE_DIR:SuperMarioKartSNESRecomp>/mods"
        COMMENT "Preloading the Super Mario Kart mod catalog")
endif()
