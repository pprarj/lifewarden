cmake_minimum_required(VERSION 3.21)

# ---------------------------------------------------------------------------
# Lifewarden - the native module of the healer's gestures.
#
# One DLL for every spell (a common pose player plus one module per spell).
# Papyrus starts a gesture through the natives of LFW_Native and hears back
# through a mod event; the DLL owns no key and no magic effect.
# ---------------------------------------------------------------------------

project(
    Lifewarden
    VERSION 1.0.0
    LANGUAGES CXX RC
)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

configure_file(
    "${CMAKE_CURRENT_SOURCE_DIR}/src/Version.h.in"
    "${CMAKE_CURRENT_BINARY_DIR}/generated/Version.h"
    @ONLY
)

# CommonLibSSE-NG comes from the git submodule at extern/commonlibsse-ng
# (alandtse/CommonLibVR, branch ng), pinned to v6.7.1 = 70c1acd.
# SE and AE in one DLL; no VR build.
set(BUILD_TESTS OFF CACHE BOOL "Disable CommonLibSSE-NG tests in consumer" FORCE)
set(ENABLE_SKYRIM_SE ON CACHE BOOL "SE/AE build" FORCE)
set(ENABLE_SKYRIM_AE ON CACHE BOOL "SE/AE build" FORCE)
set(ENABLE_SKYRIM_VR OFF CACHE BOOL "The SE/AE DLL does not target VR" FORCE)
# Keep the build machine's paths out of the file names the compiler writes into the binary: the option has to be
# set before the library is added so it reaches the library too.
if(MSVC)
    add_compile_options("/d1trimfile:${CMAKE_CURRENT_SOURCE_DIR}/" "/d1trimfile:${CMAKE_SOURCE_DIR}/")
endif()
add_subdirectory(extern/commonlibsse-ng EXCLUDE_FROM_ALL)

include(extern/commonlibsse-ng/cmake/CommonLibSSE.cmake)

add_commonlibsse_plugin(
    ${PROJECT_NAME}
    AUTHOR "Awrawra"
    SOURCES
        src/plugin.cpp
        src/PluginDeclaration.cpp
        src/Papyrus.cpp
        src/Pose/PosePlayer.cpp
        src/Pose/Skeleton.cpp
        src/Touch/ShadowArt.cpp
        src/Touch/EmbraceArt.cpp
        src/Touch/XpPay.cpp
        src/Touch/DownedArt.cpp
        src/Touch/Tomes.cpp
        src/Touch/TouchSession.cpp
        src/resources.rc
)

# Drop the generated SKSE declaration: it cannot express the Address Library
# format 5 bit that runtime 1.7.x requires; src/PluginDeclaration.cpp replaces
# it. Leaving both would fail to link on SKSEPlugin_Version.
get_target_property(lfw_sources ${PROJECT_NAME} SOURCES)
list(REMOVE_ITEM lfw_sources "${CMAKE_CURRENT_BINARY_DIR}/__${PROJECT_NAME}Plugin.cpp")
set_target_properties(${PROJECT_NAME} PROPERTIES SOURCES "${lfw_sources}")

target_compile_features(${PROJECT_NAME} PRIVATE cxx_std_23)

target_compile_options(${PROJECT_NAME} PRIVATE "/utf-8" "/we4062")  # a gesture missing from a switch without default stops the build
# windows.h would otherwise turn std::min/std::max into macros.
target_compile_definitions(${PROJECT_NAME} PRIVATE NOMINMAX)

target_include_directories(${PROJECT_NAME} PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_BINARY_DIR}/generated"
)

target_precompile_headers(${PROJECT_NAME} PRIVATE src/PCH.h)

# Reproducible build: without /Brepro the linker stamps the wall clock into the
# PE header, two builds of one source differ, and copy_if_different below never
# skips.
if(MSVC)
    target_link_options(${PROJECT_NAME} PRIVATE "/Brepro")
endif()

# ---------------------------------------------------------------------------
# Copies the DLL to the mod folder's SKSE/Plugins/ after each build. The mod
# folder mirrors Data/ and sits two levels above this file. Override with
# -DLFW_OUTPUT_FOLDER=... (empty skips the deploy).
# ---------------------------------------------------------------------------
if(NOT DEFINED LFW_OUTPUT_FOLDER AND DEFINED ENV{LFW_OUTPUT_FOLDER})
    set(LFW_OUTPUT_FOLDER "$ENV{LFW_OUTPUT_FOLDER}")
endif()
if(NOT DEFINED LFW_OUTPUT_FOLDER)
    set(LFW_OUTPUT_FOLDER "${CMAKE_CURRENT_SOURCE_DIR}/../../SKSE/Plugins")
endif()

if(LFW_OUTPUT_FOLDER)
    message(STATUS "DLL deploy folder: ${LFW_OUTPUT_FOLDER}")
    add_custom_command(
        TARGET ${PROJECT_NAME}
        POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "${LFW_OUTPUT_FOLDER}"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:${PROJECT_NAME}>" "${LFW_OUTPUT_FOLDER}"
        VERBATIM
    )
endif()
