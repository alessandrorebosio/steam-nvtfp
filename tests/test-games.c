/*
 * Checks that the shim does not get in the way of games (see "make test-games").
 * No GPU or X server needed.
 *
 *   test-games               with the shim and tests/probe-next.c preloaded:
 *                            a hook library loaded after the shim must still
 *                            resolve dlsym(RTLD_NEXT) past itself, also when
 *                            it wraps dlopen() (like the Steam overlay).
 *   test-games --check-scrub with SteamAppId set: the shim must have removed
 *                            itself from LD_PRELOAD.
 */
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv) {
    if (argc > 1 && strcmp(argv[1], "--check-scrub") == 0) {
        const char *lp = getenv("LD_PRELOAD");
        if (lp && strstr(lp, "steamwebhelper-nv-tfp-vk.so")) {
            fprintf(stderr, "FAILED: LD_PRELOAD still contains the shim in a game process: %s\n", lp);
            return 1;
        }
        printf("OK: shim removed from LD_PRELOAD in a game process (now: \"%s\")\n", lp ? lp : "");
        return 0;
    }
    puts("OK: dlsym(RTLD_NEXT) from a hook library loaded after the shim resolved past it");
    void *h = dlopen("libm.so.6", RTLD_NOW);
    if (!h || !dlsym(h, "cos")) {
        fprintf(stderr, "FAILED: dlopen()/dlsym() through a dlopen hook did not work\n");
        return 1;
    }
    puts("OK: a dlopen() hook that calls dlsym(RTLD_NEXT) does not recurse (Steam overlay case)");
    return 0;
}
