# glad (vendored)

OpenGL / WGL / GLX function loader generated via the glad2 web service at
<https://gen.glad.sh/>.

## Generator configuration

- **API:** `gl=4.6` (core profile), `wgl=1.0`, `glx=1.4`
- **Extensions:** `WGL_NV_DX_interop2`, `WGL_ARB_create_context`,
  `GLX_ARB_create_context`
- **Options:** `LOADER` (loader generation enabled)

## Generator endpoint used

Equivalent `curl` invocation (the web UI posts the same fields; the server
returns a redirect to a temporary `/generated/<hash>/glad.zip` download):

```sh
curl -L -o glad.zip https://gen.glad.sh/generate \
  --data-urlencode "generator=c" \
  --data-urlencode "api=gl=4.6" \
  --data-urlencode "api=wgl=1.0" \
  --data-urlencode "api=glx=1.4" \
  --data-urlencode "profile=gl=core" \
  --data-urlencode "extensions=WGL_NV_DX_interop2" \
  --data-urlencode "extensions=WGL_ARB_create_context" \
  --data-urlencode "extensions=GLX_ARB_create_context" \
  --data-urlencode "options=LOADER"
# The response is HTML; scrape the `/generated/<hash>/glad.zip` link and GET it.
```

Extract the zip into this directory so the tree looks like:

```
third_party/glad/
├── CMakeLists.txt
├── README.md
├── include/
│   ├── glad/gl.h
│   ├── glad/wgl.h     (Windows)
│   ├── glad/glx.h     (Linux)
│   └── KHR/khrplatform.h
└── src/
    ├── gl.c
    ├── wgl.c
    └── glx.c
```

Only the platform-appropriate `.c` file is compiled (see `CMakeLists.txt`).
