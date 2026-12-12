/*
 * Benchmark: 300 full updates of a 5120x1440 pixmap through the emulated
 * GLX_EXT_texture_from_pixmap (see "make bench").
 */
#include "common.h"
#include <sys/resource.h>

static double cpu_time(void) {
    struct rusage r;
    getrusage(RUSAGE_SELF, &r);
    return (double)(r.ru_utime.tv_sec + r.ru_stime.tv_sec) + (double)(r.ru_utime.tv_usec + r.ru_stime.tv_usec) / 1e6;
}

int main(void) {
    const int w = 5120, h = 1440, n = 300;
    setup();
    Pixmap pm = new_pixmap(w, h, 24, 0);
    GLXPixmap gp = create_pm(dpy, NULL, pm, NULL);
    new_texture();
    bind_pm(dpy, gp, 0, NULL);
    glFinish();
    double t0 = now(), c0 = cpu_time();
    for (int i = 0; i < n; i++) {
        fill(pm, 0x010101ul * (unsigned)(i & 255), 0, 0, w, h);
        bind_pm(dpy, gp, 0, NULL);
        glFlush();
    }
    glFinish();
    double t = now() - t0, c = cpu_time() - c0;
    printf("%dx%d, %d full updates: %.2f ms per update, CPU of this process %.0f%% of one core\n",
           w, h, n, t / n * 1000, c / t * 100);
    return 0;
}
