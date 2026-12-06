cmake_minimum_required(VERSION 3.24)
project(NoVignette LANGUAGES CXX)

set(VISE_ROOT "C:/Users/kahmari/Downloads/VISE-main/VISE-main" CACHE PATH
    "Path to the VISE repository or extracted SDK root")
set(VISE_SDK_INCLUDE_DIR "" CACHE PATH
    "Optional direct path to VISE sdk/include containing vise.hpp, vise_natives.hpp, and vise_game.hpp")

# Prefer an installed VISE CMake package when CMAKE_PREFIX_PATH is provided;
# fall back to VISE_ROOT/sdk/include (or VISE_SDK_INCLUDE_DIR).
find_package(VISE 0.1 CONFIG QUIET)

if(NOT TARGET vise::sdk_cpp)
    if(VISE_SDK_INCLUDE_DIR STREQUAL "" AND NOT VISE_ROOT STREQUAL "")
        if(EXISTS "${VISE_ROOT}/sdk/include/vise.hpp"
           AND EXISTS "${VISE_ROOT}/sdk/include/vise_natives.hpp"
           AND EXISTS "${VISE_ROOT}/sdk/include/vise_game.hpp")
            set(VISE_SDK_INCLUDE_DIR "${VISE_ROOT}/sdk/include")
        elseif(EXISTS "${VISE_ROOT}/include/vise.hpp"
               AND EXISTS "${VISE_ROOT}/include/vise_natives.hpp"
               AND EXISTS "${VISE_ROOT}/include/vise_game.hpp")
            set(VISE_SDK_INCLUDE_DIR "${VISE_ROOT}/include")
        endif()
    endif()

    if(NOT EXISTS "${VISE_SDK_INCLUDE_DIR}/vise.hpp"
       OR NOT EXISTS "${VISE_SDK_INCLUDE_DIR}/vise_natives.hpp"
       OR NOT EXISTS "${VISE_SDK_INCLUDE_DIR}/vise_game.hpp")
        message(FATAL_ERROR
            "Could not locate VISE SDK headers (vise.hpp + vise_natives.hpp + vise_game.hpp). "
            "Pass -DCMAKE_PREFIX_PATH=<sdk-prefix>, -DVISE_ROOT=<vise-root>, "
            "or -DVISE_SDK_INCLUDE_DIR=<path/to/sdk/include>.")
    endif()

    add_library(vise_sdk_local INTERFACE)
    target_include_directories(vise_sdk_local INTERFACE "${VISE_SDK_INCLUDE_DIR}")
    target_compile_features(vise_sdk_local INTERFACE cxx_std_20)
    add_library(vise::sdk_cpp ALIAS vise_sdk_local)
endif()

if(WIN32)
    set(VISE_PLUGIN_SUFFIX ".asi")
else()
    set(VISE_PLUGIN_SUFFIX ".so")
endif()

add_library(no_vignette MODULE src/no_vignette_patch.cpp)
target_link_libraries(no_vignette PRIVATE vise::sdk_cpp)
if(NOT VISE_ROOT STREQUAL "" AND EXISTS "${VISE_ROOT}/sdk/include/vise_game.hpp")
    target_include_directories(no_vignette AFTER PRIVATE "${VISE_ROOT}/sdk/include")
endif()
target_compile_features(no_vignette PRIVATE cxx_std_20)
set_target_properties(no_vignette PROPERTIES
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    CXX_VISIBILITY_PRESET hidden
    PREFIX ""
    SUFFIX "${VISE_PLUGIN_SUFFIX}"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/modules"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/modules"
)

if(MSVC)
    target_compile_options(no_vignette PRIVATE /W4 /permissive-)
else()
    target_compile_options(no_vignette PRIVATE -Wall -Wextra -Wpedantic)
endif()
