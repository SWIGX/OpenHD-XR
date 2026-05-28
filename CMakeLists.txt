cmake_minimum_required(VERSION 4.3)
project(gargoyle LANGUAGES CXX C)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set_property(GLOBAL PROPERTY USE_FOLDERS ON)

if (MSVC)
    # NOMINMAX drops the windows.h min/max macros that collide with std::min/max;
    # WIN32_LEAN_AND_MEAN trims windows.h to the subset we actually use.
    add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN)
endif ()

if (WIN32)
    # Define WINAPI_PARTITION_SYSTEM=0 for compilers (like MinGW) whose
    # winapifamily.h lacks it, preventing -Werror=undef from breaking the build.
    add_compile_definitions(WINAPI_PARTITION_SYSTEM=0)
endif ()

option(GARGOYLE_BUILD_TESTS "Build unit tests" ON)

add_subdirectory(vendor)

# Strictly enforce warning levels and standard conformance on our own codebase
if (MSVC)
    # /permissive-     : strict standard conformance
    # /Zc:__cplusplus  : make __cplusplus reflect the real standard (MSVC quirk)
    # /Zc:preprocessor : standards-conformant preprocessor; required for
    #                    __VA_OPT__ (used by base/check.h's GG_CHECK family).
    # /EHsc            : standard C++ exception model. We do not write try/catch,
    #                    but the STL implicitly requires this when any
    #                    transitively-included header may throw (filesystem,
    #                    fstream, FFmpeg's C++-compiled wrappers, etc.).
    # /utf-8           : source + execution charset UTF-8 (spdlog etc. expect it)
    add_compile_options(/W4 /permissive- /Zc:__cplusplus /Zc:preprocessor /EHsc /utf-8)
else ()
    add_compile_options(-Wall -Wextra -Wpedantic)
endif ()

add_subdirectory(src)
if (GARGOYLE_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif ()
