/* Shared by gl-tests.c and bench.c: an X window with a GLX context, and the
 * emulated extension functions, looked up as Steam does. */
#pragma once
#define _GNU_SOURCE
#define GL_GLEXT_PROTOTYPES
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <GL/gl.h>
#include <GL/glext.h>
#include <GL/glx.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static Display *dpy;
static Window win;
static XVisualInfo *vi;
static GLXContext ctx;
static GLXPixmap (*create_pm)(Display *, GLXFBConfig, Pixmap, const int *);
static void (*bind_pm)(Display *, GLXDrawable, int, const int *);
static void (*destroy_pm)(Display *, GLXPixmap);

static inline double now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

static inline void *gpa(const char *name) {
    void *p = (void *)glXGetProcAddressARB((const GLubyte *)name);
    if (!p) { fprintf(stderr, "missing %s\n", name); exit(1); }
    return p;
}

static inline void setup(void) {
    XInitThreads();
    dpy = XOpenDisplay(NULL);
    int att[] = { GLX_RGBA, GLX_DOUBLEBUFFER, None };
    vi = dpy ? glXChooseVisual(dpy, DefaultScreen(dpy), att) : NULL;
    if (!vi) { fprintf(stderr, "no X display with GLX\n"); exit(1); }
    Window root = RootWindow(dpy, vi->screen);
    XSetWindowAttributes swa = { .colormap = XCreateColormap(dpy, root, vi->visual, AllocNone) };
    win = XCreateWindow(dpy, root, 0, 0, 64, 64, 0, vi->depth, InputOutput, vi->visual, CWColormap, &swa);
    ctx = glXCreateContext(dpy, vi, NULL, True);
    glXMakeCurrent(dpy, win, ctx);
    create_pm = gpa("glXCreatePixmap");
    bind_pm = gpa("glXBindTexImageEXT");
    destroy_pm = gpa("glXDestroyPixmap");
}

static inline void fill(Pixmap p, unsigned long color, int x, int y, int w, int h) {
    GC gc = XCreateGC(dpy, p, 0, NULL);
    XSetForeground(dpy, gc, color);
    XFillRectangle(dpy, p, gc, x, y, (unsigned)w, (unsigned)h);
    XFreeGC(dpy, gc);
    XSync(dpy, False);
}

static inline Pixmap new_pixmap(int w, int h, int depth, unsigned long color) {
    Pixmap p = XCreatePixmap(dpy, RootWindow(dpy, vi->screen), (unsigned)w, (unsigned)h, (unsigned)depth);
    fill(p, color, 0, 0, w, h);
    return p;
}

static inline GLuint new_texture(void) {
    GLuint t;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    return t;
}
