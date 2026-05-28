# Static lib; linked into the main app to resolve GL / WGL / GLX entry points at runtime.
add_library(glad STATIC src/gl.c)
target_include_directories(glad PUBLIC include)
if (WIN32)
    target_sources(glad PRIVATE src/wgl.c)
    # wgl.c references wglGetProcAddress; any consumer that calls into the
    # WGL entry points (wglCreateContext/MakeCurrent/...) needs opengl32 too.
    # PUBLIC so it propagates to anyone linking `glad`.
    target_link_libraries(glad PUBLIC opengl32)
elseif (UNIX AND NOT APPLE)
    target_sources(glad PRIVATE src/glx.c)
    target_link_libraries(glad PUBLIC GL X11)
endif ()
