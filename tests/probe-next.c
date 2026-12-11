/*
 * A tiny hook library, like the Steam overlay or MangoHud: it wraps puts()
 * and dlopen() and finds the real ones with dlsym(RTLD_NEXT). Preloaded after
 * the shim, it must get libc's functions, not its own (see "make test-games").
 *
 * The dlopen() wrapper looks the real dlopen up on every call, as Steam's
 * gameoverlayrenderer.so does: if the shim's dlsym() called dlopen() itself,
 * the two would recurse into each other until the stack overflows.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <unistd.h>

static void fail(const char *msg) {
    write(2, msg, __builtin_strlen(msg));
    _exit(2);
}

int puts(const char *s) {
    static int (*real)(const char *);
    if (!real) real = (int (*)(const char *))dlsym(RTLD_NEXT, "puts");
    if (!real || real == puts) fail("FAILED: dlsym(RTLD_NEXT) gave the hook library its own puts\n");
    return real(s);
}

void *dlopen(const char *file, int mode) {
    static __thread int depth;
    if (++depth > 8) fail("FAILED: dlsym() and a dlopen() hook recurse into each other\n");
    void *(*real)(const char *, int) = (void *(*)(const char *, int))dlsym(RTLD_NEXT, "dlopen");
    if (!real || real == dlopen) fail("FAILED: dlsym(RTLD_NEXT) gave the hook library its own dlopen\n");
    void *h = real(file, mode);
    depth--;
    return h;
}
