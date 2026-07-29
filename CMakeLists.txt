cmake_minimum_required(VERSION 3.16)
project(SuperMarioKartSNESRecomp C)
set(CMAKE_C_STANDARD 11)

set(SNESRECOMP_ROOT "F:/Projects/snesrecomp/_wt_smk_dsp1_snesrecomp" CACHE PATH
    "Path to the snesrecomp checkout used by this game")
set(SNESRECOMP_SDL_BACKEND "SDL2" CACHE STRING
    "Desktop SDL backend (SDL3 or SDL2)")
include(${SNESRECOMP_ROOT}/runner/runner.cmake)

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

add_executable(SuperMarioKartSNESRecompHeadless
    ${SNESRECOMP_RUNNER_SOURCES}
    ${SMK_GEN_SOURCES}
    src/headless_host.c
    src/headless_main.c
    src/smk_runtime.c
)

add_executable(SuperMarioKartSNESRecomp
    ${SNESRECOMP_RUNNER_SOURCES}
    ${SMK_GEN_SOURCES}
    src/sdl_main.c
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
snesrecomp_target_sdl(SuperMarioKartSNESRecomp)
