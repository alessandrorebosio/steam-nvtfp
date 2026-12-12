/*
 * Activation checks without a GPU or X server (see tests/no-gpu.sh).
 *   advertised [args]    print yes/no: does the process see the extension?
 *   plugin <library>     glXGetProcAddressARB() called from an RTLD_LOCAL library
 */
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv) {
    if (argc > 2 && strcmp(argv[1], "plugin") == 0) {
        void *h = dlopen(argv[2], RTLD_NOW | RTLD_LOCAL);
        if (!h) { fprintf(stderr, "%s\n", dlerror()); return 1; }
        void *(*lookup)(void) = (void *(*)(void))dlsym(h, "plugin_lookup");
        puts(lookup && lookup() ? "found" : "NULL");
        return 0;
    }
    const char *(*query)(void *, int) = (const char *(*)(void *, int))dlsym(RTLD_DEFAULT, "glXQueryExtensionsString");
    if (!query) { fprintf(stderr, "no glXQueryExtensionsString\n"); return 1; }
    puts(strstr(query(NULL, 0), "GLX_EXT_texture_from_pixmap") ? "yes" : "no");
    return 0;
}
