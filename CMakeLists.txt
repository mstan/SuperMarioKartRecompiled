cmake_minimum_required(VERSION 3.16)
project(SuperMarioKartSNESRecomp C)
set(CMAKE_C_STANDARD 11)

set(SNESRECOMP_ROOT "F:/Projects/snesrecomp/_wt_smk_dsp1_snesrecomp" CACHE PATH
    "Path to the snesrecomp checkout used by this game")
include(${SNESRECOMP_ROOT}/runner/runner.cmake)

file(GLOB SMK_GEN_SOURCES CONFIGURE_DEPENDS
    ${CMAKE_SOURCE_DIR}/src/gen/*.c)
if(NOT SMK_GEN_SOURCES)
    message(FATAL_ERROR
        "src/gen/ is empty - stage verified smk.sfc and run "
        "`bash tools/regen.sh` before building.")
endif()

add_library(SuperMarioKartSNESRecomp STATIC
    ${SMK_GEN_SOURCES}
)

target_include_directories(SuperMarioKartSNESRecomp PRIVATE
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/recomp
    ${SNESRECOMP_RUNNER_INCLUDE_DIRS}
)

target_compile_definitions(SuperMarioKartSNESRecomp PRIVATE
    SMW_DISABLE_LM=1
    SYSTEM_VOLUME_MIXER_AVAILABLE=0
    SNESRECOMP_TRACE=$<BOOL:${SNESRECOMP_ENABLE_TRACE}>
    SNESRECOMP_REVERSE_DEBUG=0
)

if(NOT MSVC)
    target_compile_options(SuperMarioKartSNESRecomp PRIVATE
        $<$<COMPILE_LANGUAGE:C>:-w;-Wno-implicit-function-declaration>)
endif()
