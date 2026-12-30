cmake_minimum_required(VERSION 3.21)

project(NOVASynthCLAP VERSION 1.5.5 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(NOVA_SYNTH_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/..")
set(JUCE_MODULES_DIR "${NOVA_SYNTH_ROOT}/third_party/JUCE/modules")
# Requires free-audio/clap-juce-extensions pinned at b37119e4ddf7da3cc386370ae51831c6b37c0333
# with clap/clap-juce-extensions-juce6.patch applied for JUCE 6.0 compatibility.
set(CLAP_EXT_DIR "${NOVA_SYNTH_ROOT}/third_party/clap-juce-extensions")

set(NOVASYNTH_ARCHIVE "${NOVA_SYNTH_ROOT}/plugin/builds/linux_vst/build/NOVASynth.a"
    CACHE FILEPATH "Path to prebuilt NOVASynth.a")
set(NOVASYNTH_FX_ARCHIVE "${NOVA_SYNTH_ROOT}/plugin/builds/linux_vst_fx/build/NOVASynthFX.a"
    CACHE FILEPATH "Path to prebuilt NOVASynthFX.a")

set(CLAP_JUCE_EXTENSIONS_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
add_subdirectory("${CLAP_EXT_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/clap_juce_ext" EXCLUDE_FROM_ALL)

find_package(PkgConfig REQUIRED)
pkg_check_modules(ALSA REQUIRED IMPORTED_TARGET alsa)
pkg_check_modules(FREETYPE2 REQUIRED IMPORTED_TARGET freetype2)
pkg_check_modules(CURL REQUIRED IMPORTED_TARGET libcurl)

function(add_nova_clap_target)
    set(options IS_FX)
    set(oneValueArgs TARGET OUTPUT_NAME ARCHIVE JLC_DIR CLAP_ID)
    set(multiValueArgs CLAP_FEATURES)
    cmake_parse_arguments(NC "${options}" "${oneValueArgs}" "${multiValueArgs}" ${ARGN})

    if(NOT EXISTS "${NC_ARCHIVE}")
        message(WARNING "Archive not found for ${NC_TARGET}: ${NC_ARCHIVE} (skipping)")
        return()
    endif()

    set(CLAP_WRAPPER_SRC "${CLAP_EXT_DIR}/src/wrapper/clap-juce-wrapper.cpp")
    add_library(${NC_TARGET} MODULE "${CLAP_WRAPPER_SRC}")

    set(FEATURES_PARSED "")
    foreach(feat IN LISTS NC_CLAP_FEATURES)
        list(APPEND FEATURES_PARSED "\"${feat}\"")
    endforeach()
    list(JOIN FEATURES_PARSED ", " FEATURES_JOINED)

    target_include_directories(${NC_TARGET} PRIVATE
        "${NC_JLC_DIR}"
        "${JUCE_MODULES_DIR}"
        "${CLAP_EXT_DIR}/include"
        "${NOVA_SYNTH_ROOT}/src/common"
        "${NOVA_SYNTH_ROOT}/src/plugin"
    )

    target_compile_options(${NC_TARGET} PRIVATE
        -include "${NC_JLC_DIR}/AppConfig.h"
        -fPIC
        -fvisibility=hidden
        -fvisibility-inlines-hidden
        -ffast-math
        -ftree-vectorize
        -ftree-slp-vectorize
        -funroll-loops
        -Wno-free-nonheap-object
        $<$<CONFIG:Release>:-O3>
        $<$<CONFIG:Release>:-flto=auto>
        $<$<CONFIG:Debug>:-g>
        $<$<CONFIG:Debug>:-O0>
    )

    target_compile_definitions(${NC_TARGET} PRIVATE
        LINUX=1
        NO_AUTH=1
        JUCE_USE_XRANDR=0
        JUCE_OPENGL3=1
        JUCE_DSP_USE_SHARED_FFTW=1
        JUCE_GLOBAL_MODULE_SETTINGS_INCLUDED=1
        JucePlugin_Build_VST=0
        JucePlugin_Build_VST3=0
        JucePlugin_Build_AU=0
        JucePlugin_Build_AUv3=0
        JucePlugin_Build_RTAS=0
        JucePlugin_Build_AAX=0
        JucePlugin_Build_Standalone=0
        JucePlugin_Build_Unity=0
        CLAP_ID="${NC_CLAP_ID}"
        CLAP_FEATURES=${FEATURES_JOINED}
        CLAP_MANUAL_URL=""
        CLAP_SUPPORT_URL=""
        CLAP_MISBEHAVIOUR_HANDLER_LEVEL=Ignore
        CLAP_CHECKING_LEVEL=Minimal
        CLAP_PROCESS_EVENTS_RESOLUTION_SAMPLES=64
        CLAP_ALWAYS_SPLIT_BLOCK=0
        CLAP_USE_JUCE_PARAMETER_RANGES=CLAP_USE_JUCE_PARAMETER_RANGES_OFF
        CLAP_SUPPORTS_CUSTOM_FACTORY=0
        NOVA_CLAP_DEFAULT_MACRO_REMOTE_CONTROLS=1
        $<$<BOOL:${NC_IS_FX}>:NOVA_FX_PLUGIN=1>
        $<$<CONFIG:Release>:NDEBUG=1>
        $<$<CONFIG:Debug>:DEBUG=1>
        $<$<CONFIG:Debug>:_DEBUG=1>
    )

    set_target_properties(${NC_TARGET} PROPERTIES
        PREFIX ""
        SUFFIX ".clap"
        OUTPUT_NAME "${NC_OUTPUT_NAME}"
        POSITION_INDEPENDENT_CODE ON
        C_VISIBILITY_PRESET hidden
        CXX_VISIBILITY_PRESET hidden
        VISIBILITY_INLINES_HIDDEN ON
    )

    target_link_options(${NC_TARGET} PRIVATE
        -Wl,--no-undefined
        -fvisibility=hidden
        -fvisibility-inlines-hidden
        -ffast-math
        -Wno-free-nonheap-object
        $<$<CONFIG:Release>:-flto=auto>
    )

    target_link_libraries(${NC_TARGET} PRIVATE
        clap_juce_extensions
        clap-core
        clap-helpers
        "${NC_ARCHIVE}"
        PkgConfig::ALSA
        PkgConfig::FREETYPE2
        PkgConfig::CURL
        GL
        rt
        dl
        pthread
    )
endfunction()

add_nova_clap_target(
    TARGET NOVASynth_CLAP
    OUTPUT_NAME "NOVASynth"
    ARCHIVE "${NOVASYNTH_ARCHIVE}"
    JLC_DIR "${NOVA_SYNTH_ROOT}/plugin/JuceLibraryCode"
    CLAP_ID "audio.nova.synth"
    CLAP_FEATURES instrument synthesizer stereo
)

add_nova_clap_target(
    TARGET NOVASynthFX_CLAP
    OUTPUT_NAME "NOVASynthFX"
    ARCHIVE "${NOVASYNTH_FX_ARCHIVE}"
    JLC_DIR "${NOVA_SYNTH_ROOT}/plugin/JuceLibraryCodeFx"
    CLAP_ID "audio.nova.synth.fx"
    CLAP_FEATURES audio-effect multi-effects stereo
    IS_FX
)
