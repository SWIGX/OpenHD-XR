# Small base library shared by app, net, video, render, and tests.
add_library(gargoyle_base STATIC
        metrics/snapshot_logger.cc
        base/log.cc
)
target_include_directories(gargoyle_base PUBLIC .)
target_link_libraries(gargoyle_base PUBLIC spdlog::spdlog hdr_histogram_static)

add_library(gargoyle_app STATIC
        app/gargoyle.cc
        app/cli.cc
        app/config.cc
)
target_link_libraries(gargoyle_app PUBLIC gargoyle_base tomlplusplus::tomlplusplus)

add_library(gargoyle_net STATIC
        net/udp_socket.cc
)
target_link_libraries(gargoyle_net PUBLIC gargoyle_base)
if (WIN32)
    target_link_libraries(gargoyle_net PUBLIC Ws2_32)
endif ()

add_library(gargoyle_rtp STATIC
        net/rtp_header.cc
)
target_link_libraries(gargoyle_rtp PUBLIC gargoyle_base)

include(${PROJECT_SOURCE_DIR}/cmake/find_ffmpeg.cmake)
gargoyle_find_ffmpeg(GARGOYLE_FFMPEG_FOUND)

add_library(gargoyle_video STATIC
        video/decoder/ffmpeg_decoder.cc
)
target_link_libraries(gargoyle_video PUBLIC gargoyle_base gargoyle_rtp)
if (GARGOYLE_FFMPEG_FOUND)
    target_compile_definitions(gargoyle_video PRIVATE GARGOYLE_HAS_FFMPEG)
    target_link_libraries(gargoyle_video PRIVATE FFmpeg::FFmpeg)
endif ()

# Audio pipeline skeleton. Header-only today; future Opus + WASAPI sources
# get added here (matching the gargoyle_video shape).
add_library(gargoyle_audio INTERFACE)
target_link_libraries(gargoyle_audio INTERFACE gargoyle_base gargoyle_rtp)

add_library(gargoyle_hud STATIC
        hud/canvas.cc
        hud/hud_renderer.cc
        hud/metrics_panel.cc
)
target_link_libraries(gargoyle_hud PUBLIC gargoyle_base glad)

add_library(gargoyle_render STATIC
        render/flat_renderer.cc
        render/ga_geometry.cc
        render/video_quad.cc
        render/xr_context.cc
        render/xr_hud_swapchain.cc
        render/xr_layers.cc
        render/xr_renderer.cc
        render/xr_video_swapchain.cc
)
# Platform GL-context creation for OpenXR. Linux runtime validation is
# deferred, but the network target above remains renderer-independent.
if (WIN32)
    target_sources(gargoyle_render PRIVATE
            render/gl_context_xr_win32.cc
            render/interop/d3d11_gl_interop_texture.cc
    )
    target_link_libraries(gargoyle_render PRIVATE d3d11 dxgi)
elseif (UNIX AND NOT APPLE)
    target_sources(gargoyle_render PRIVATE
            render/interop/dmabuf_egl_texture.cc
    )
    target_link_libraries(gargoyle_render PRIVATE EGL va)
endif ()
target_link_libraries(gargoyle_render PUBLIC
        gargoyle_base
        gargoyle_hud
        SDL3::SDL3-static
        glad
        openxr_loader
)
target_link_libraries(gargoyle_app PUBLIC
        gargoyle_net
        gargoyle_video
        gargoyle_render
)

# Aggregate application library for the executable.
add_library(gargoyle_core INTERFACE)
target_link_libraries(gargoyle_core INTERFACE
        gargoyle_app
        gargoyle_hud
        gargoyle_net
        gargoyle_rtp
        gargoyle_video
        gargoyle_audio
        gargoyle_render
)

# Main executable. Sources accumulate across later tasks via target_sources().
add_executable(gargoyle
        main.cc
)
target_link_libraries(gargoyle PRIVATE gargoyle_core)
set_target_properties(gargoyle PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin
)
if (WIN32 AND GARGOYLE_FFMPEG_FOUND AND GARGOYLE_FFMPEG_RUNTIME_DIR)
    add_custom_command(TARGET gargoyle POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory
                    "${GARGOYLE_FFMPEG_RUNTIME_DIR}"
                    "$<TARGET_FILE_DIR:gargoyle>"
            COMMENT "Copying FFmpeg runtime DLLs")
endif ()
