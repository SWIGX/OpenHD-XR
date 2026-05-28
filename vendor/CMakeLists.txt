# All vendored dependencies are built statically and linked into gargoyle
# directly.

set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)

set(SDL_STATIC       ON  CACHE BOOL "" FORCE)
set(SDL_SHARED       OFF CACHE BOOL "" FORCE)
set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
set(SDL_TESTS        OFF CACHE BOOL "" FORCE)
set(SDL_TEST         OFF CACHE BOOL "" FORCE)
add_subdirectory(SDL EXCLUDE_FROM_ALL)

# OpenXR-SDK. With DYNAMIC_LOADER and BUILD_API_LAYERS both off, only the
# openxr_loader static target is produced
set(DYNAMIC_LOADER           OFF CACHE BOOL "" FORCE)
set(BUILD_API_LAYERS         OFF CACHE BOOL "" FORCE)
set(BUILD_TESTS              OFF CACHE BOOL "" FORCE)
set(BUILD_CONFORMANCE_TESTS  OFF CACHE BOOL "" FORCE)
add_subdirectory(OpenXR-SDK EXCLUDE_FROM_ALL)

set(SPDLOG_BUILD_EXAMPLE OFF CACHE BOOL "" FORCE)
set(SPDLOG_BUILD_TESTS   OFF CACHE BOOL "" FORCE)
add_subdirectory(spdlog EXCLUDE_FROM_ALL)

# glad (vendored, not a submodule - see vendor/glad/README.md).
add_subdirectory(glad)

add_library(doctest INTERFACE)
target_include_directories(doctest INTERFACE doctest/doctest)

# tomlplusplus and hdrhistogram-c are git submodules.
add_subdirectory(tomlplusplus EXCLUDE_FROM_ALL)

set(HDR_LOG_REQUIRED DISABLED CACHE STRING "" FORCE)
set(HDR_HISTOGRAM_BUILD_SHARED   OFF CACHE BOOL "" FORCE)
set(HDR_HISTOGRAM_BUILD_STATIC   ON  CACHE BOOL "" FORCE)
set(HDR_HISTOGRAM_INSTALL_SHARED OFF CACHE BOOL "" FORCE)
set(HDR_HISTOGRAM_INSTALL_STATIC OFF CACHE BOOL "" FORCE)
set(HDR_HISTOGRAM_BUILD_PROGRAMS OFF CACHE BOOL "" FORCE)
add_subdirectory(hdrhistogram-c EXCLUDE_FROM_ALL)
