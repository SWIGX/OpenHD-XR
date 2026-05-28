# Resolve FFmpeg dev libraries (avcodec / avutil / swscale / avformat).
#
# Search order:
#   1. Skip on Android - the AMediaCodec backend lives in a sibling file
#      pair and FFmpeg is not used.
#   2. FFMPEG_ROOT (CMake var or env var) - point at the root of a prebuilt
#      shared-libs install (e.g. BtbN's ffmpeg-master-latest-win64-gpl-shared
#      on Windows, or any extracted dev archive). Expects include/, lib/, bin/.
#   3. pkg-config - typical Linux path with system packages installed.
#
# On success: defines an INTERFACE IMPORTED target FFmpeg::FFmpeg, sets the
# given out_found variable to TRUE, and (on Windows when FFMPEG_ROOT/bin
# exists) sets GARGOYLE_FFMPEG_RUNTIME_DIR for the post-build DLL copy.
#
# On failure: out_found is FALSE. The build still completes; FfmpegDecoder
# falls back to its unavailable-stub branch.

function(gargoyle_find_ffmpeg out_found)
  set(${out_found} FALSE PARENT_SCOPE)
  set(GARGOYLE_FFMPEG_RUNTIME_DIR "" PARENT_SCOPE)

  if(ANDROID)
    message(STATUS "FFmpeg disabled for Android builds; use AMediaCodec backend")
    return()
  endif()

  if(TARGET FFmpeg::FFmpeg)
    set(${out_found} TRUE PARENT_SCOPE)
    return()
  endif()

  set(_ffmpeg_root "")
  if(DEFINED FFMPEG_ROOT AND NOT FFMPEG_ROOT STREQUAL "")
    set(_ffmpeg_root "${FFMPEG_ROOT}")
  elseif(DEFINED ENV{FFMPEG_ROOT} AND NOT "$ENV{FFMPEG_ROOT}" STREQUAL "")
    set(_ffmpeg_root "$ENV{FFMPEG_ROOT}")
  endif()

  if(_ffmpeg_root AND EXISTS "${_ffmpeg_root}")
    find_path(_ffmpeg_include_dir
      NAMES libavcodec/avcodec.h
      PATHS "${_ffmpeg_root}/include"
      NO_DEFAULT_PATH
      NO_CACHE
    )
    find_library(_avcodec_lib  NAMES avcodec  PATHS "${_ffmpeg_root}/lib" NO_DEFAULT_PATH NO_CACHE)
    find_library(_avutil_lib   NAMES avutil   PATHS "${_ffmpeg_root}/lib" NO_DEFAULT_PATH NO_CACHE)
    find_library(_swscale_lib  NAMES swscale  PATHS "${_ffmpeg_root}/lib" NO_DEFAULT_PATH NO_CACHE)
    find_library(_avformat_lib NAMES avformat PATHS "${_ffmpeg_root}/lib" NO_DEFAULT_PATH NO_CACHE)

    if(_ffmpeg_include_dir AND _avcodec_lib AND _avutil_lib AND _swscale_lib AND _avformat_lib)
      add_library(FFmpeg::FFmpeg INTERFACE IMPORTED)
      set_target_properties(FFmpeg::FFmpeg PROPERTIES
        INTERFACE_INCLUDE_DIRECTORIES "${_ffmpeg_include_dir}"
        INTERFACE_LINK_LIBRARIES "${_avcodec_lib};${_avutil_lib};${_swscale_lib};${_avformat_lib}"
      )
      message(STATUS "Using FFmpeg from FFMPEG_ROOT=${_ffmpeg_root}")
      set(${out_found} TRUE PARENT_SCOPE)
      if(EXISTS "${_ffmpeg_root}/bin")
        set(GARGOYLE_FFMPEG_RUNTIME_DIR "${_ffmpeg_root}/bin" PARENT_SCOPE)
      endif()
      return()
    endif()
    message(WARNING "FFMPEG_ROOT=${_ffmpeg_root} did not contain a usable include/ + lib/ tree")
  endif()

  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(GARGOYLE_PC_FFMPEG QUIET IMPORTED_TARGET
      libavcodec libavutil libswscale libavformat)
    if(GARGOYLE_PC_FFMPEG_FOUND)
      add_library(FFmpeg::FFmpeg INTERFACE IMPORTED)
      set_target_properties(FFmpeg::FFmpeg PROPERTIES
        INTERFACE_LINK_LIBRARIES PkgConfig::GARGOYLE_PC_FFMPEG)
      message(STATUS "Using FFmpeg from pkg-config")
      set(${out_found} TRUE PARENT_SCOPE)
      return()
    endif()
  endif()

  message(STATUS "FFmpeg install not found; decoder backend will report unavailable")
endfunction()
