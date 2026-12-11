/*
 * A tiny hook library, like the Steam overlay or MangoHud: it wraps puts()
 * and finds the real one with dlsym(RTLD_NEXT). Preloaded after the shim,
 * it must get libc's puts, not its own (see "make test-games").
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>
#include <unistd.h>

int puts(const char *s) {
    static int (*real)(const char *);
    if (!real) real = (int (*)(const char *))dlsym(RTLD_NEXT, "puts");
    if (!real || real == puts) {
        static const char msg[] = "FAILED: dlsym(RTLD_NEXT) gave the hook library its own puts\n";
        write(2, msg, sizeof(msg) - 1);
        _exit(2);
    }
    return real(s);
}
