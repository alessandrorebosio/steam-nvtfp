/*
 * Stand-in for libGL (no GPU or X server needed), used by tests/no-gpu.sh:
 *   - preloaded after the shim, a driver with or without
 *     GLX_EXT_texture_from_pixmap (FAKE_TFP=1);
 *   - built as libGL.so.1, a libGL that only an RTLD_LOCAL library loads.
 */
#include <stdlib.h>
#include <string.h>

const char *glXQueryExtensionsString(void *dpy, int screen) {
    (void)dpy; (void)screen;
    return getenv("FAKE_TFP") ? "GLX_ARB_create_context GLX_EXT_texture_from_pixmap" : "GLX_ARB_create_context";
}

static void bind_tex(void) {}

void *glXGetProcAddressARB(const unsigned char *name) {
    if (strcmp((const char *)name, "glXQueryExtensionsString") == 0) return (void *)glXQueryExtensionsString;
    return (void *)bind_tex;
}
