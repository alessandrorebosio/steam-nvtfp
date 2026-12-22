/*
 * Functional tests for steamwebhelper-nv-tfp-vk.so, one per run:
 *   steamwebhelper <test>
 * Built as a binary named "steamwebhelper" and run with the shim preloaded
 * (see "make test"). Needs Xwayland on an NVIDIA GPU.
 */
#include "common.h"
#include <dirent.h>
#include <pthread.h>
#include <signal.h>
#include <sys/time.h>
#include <unistd.h>

static int failed;

/* ARGB of one pixel of the bound texture; 1 if there is no such pixel. */
static unsigned px(int x, int y) {
    int w = 0, h = 0;
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &h);
    if (x >= w || y >= h) return 1;
    unsigned *buf = malloc((size_t)w * (size_t)h * 4);
    glGetTexImage(GL_TEXTURE_2D, 0, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, buf);
    unsigned v = buf[y * w + x];
    free(buf);
    return v;
}

static void expect(const char *what, unsigned got, unsigned want) {
    if (got == want) return;
    fprintf(stderr, "  %s: got %08x, expected %08x\n", what, got, want);
    failed = 1;
}

#define RED    0xFFFF0000u
#define GREEN  0xFF00FF00u
#define BLUE   0xFF0000FFu
#define YELLOW 0xFFFFFF00u
#define RGB(c) ((c) & 0xFFFFFF)

static void test_copy(void) {
    if (!strstr(glXQueryExtensionsString(dpy, 0), "GLX_EXT_texture_from_pixmap")) {
        fprintf(stderr, "  extension not advertised\n");
        failed = 1;
    }
    Pixmap a = new_pixmap(64, 64, 24, RGB(RED)), b = new_pixmap(64, 64, 24, RGB(YELLOW));
    GLXPixmap ga = create_pm(dpy, NULL, a, NULL), gb = create_pm(dpy, NULL, b, NULL);
    new_texture();
    bind_pm(dpy, ga, 0, NULL);
    expect("first copy", px(0, 0), RED);
    fill(a, RGB(BLUE), 10, 10, 5, 5);
    bind_pm(dpy, ga, 0, NULL);
    expect("small update", px(12, 12), BLUE);
    expect("rest unchanged", px(0, 0), RED);
    bind_pm(dpy, gb, 0, NULL);
    expect("other pixmap, same texture", px(12, 12), YELLOW);
    bind_pm(dpy, ga, 0, NULL);
    expect("back to the first", px(12, 12), BLUE);
    destroy_pm(dpy, ga);
    destroy_pm(dpy, gb);
}

static void test_alpha(void) {
    Pixmap a = new_pixmap(64, 64, 32, 0x40102030);
    GLXPixmap g = create_pm(dpy, NULL, a, NULL);
    new_texture();
    bind_pm(dpy, g, 0, NULL);
    expect("32-bit pixmap keeps alpha", px(5, 5), 0x40102030);
}

/* An unchanged pixmap must not be copied again: what we write into the
 * texture in between survives. */
static void test_skip(void) {
    Pixmap a = new_pixmap(64, 64, 24, RGB(RED));
    GLXPixmap g = create_pm(dpy, NULL, a, NULL);
    new_texture();
    bind_pm(dpy, g, 0, NULL);
    unsigned mark = BLUE;
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 1, 1, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, &mark);
    bind_pm(dpy, g, 0, NULL);
    expect("unchanged pixmap skipped", px(0, 0), BLUE);
    fill(a, RGB(GREEN), 0, 0, 64, 64);
    bind_pm(dpy, g, 0, NULL);
    expect("changed pixmap copied", px(0, 0), GREEN);
}

/* The helper must survive the thread that started it. */
static GLXPixmap thread_gp;
static void *bind_thread(void *arg) {
    glXMakeCurrent(dpy, win, ctx);
    new_texture();
    bind_pm(dpy, thread_gp, 0, NULL);
    expect("bind in a thread", px(0, 0), RED);
    glXMakeCurrent(dpy, None, NULL);
    return arg;
}

static pid_t helper_pid(void) {
    pid_t found = 0;
    DIR *d = opendir("/proc");
    for (struct dirent *e; d && (e = readdir(d));) {
        char path[300], name[64] = "", state = 0;
        int ppid = 0;
        snprintf(path, sizeof(path), "/proc/%s/stat", e->d_name);
        FILE *f = fopen(path, "r");
        if (!f) continue;
        if (fscanf(f, "%*d (%63[^)]) %c %d", name, &state, &ppid) == 3 && ppid == getpid() &&
            state != 'Z' && strcmp(name, "nvtfp-helper") == 0) found = atoi(e->d_name);
        fclose(f);
    }
    if (d) closedir(d);
    return found;
}

static void test_thread(void) {
    Pixmap a = new_pixmap(64, 64, 24, RGB(RED));
    thread_gp = create_pm(dpy, NULL, a, NULL);
    glXMakeCurrent(dpy, None, NULL);
    pthread_t t;
    pthread_create(&t, NULL, bind_thread, NULL);
    pthread_join(t, NULL);
    usleep(300000);
    expect("helper still running", helper_pid() != 0, 1);
    glXMakeCurrent(dpy, win, ctx);
    GLXPixmap g = create_pm(dpy, NULL, new_pixmap(64, 64, 24, RGB(GREEN)), NULL);
    new_texture();
    bind_pm(dpy, g, 0, NULL);
    expect("bind after the thread exited", px(0, 0), GREEN);
}

/* If the helper dies, existing pixmaps must recover on the next bind. */
static void test_restart(void) {
    Pixmap a = new_pixmap(64, 64, 24, RGB(RED));
    GLXPixmap g = create_pm(dpy, NULL, a, NULL);
    new_texture();
    bind_pm(dpy, g, 0, NULL);
    expect("before", px(0, 0), RED);
    pid_t p = helper_pid();
    if (!p) { fprintf(stderr, "  no helper process\n"); failed = 1; return; }
    kill(p, SIGKILL);
    usleep(100000);
    fill(a, RGB(GREEN), 0, 0, 64, 64);
    bind_pm(dpy, g, 0, NULL);
    expect("after the helper was killed", px(0, 0), GREEN);
    expect("new helper", helper_pid() != 0 && helper_pid() != p, 1);
}

/* Signals must not be taken for a helper failure. */
static void on_alarm(int sig) { (void)sig; }
static void test_signals(void) {
    int w = 5120, h = 1440;
    Pixmap a = new_pixmap(w, h, 24, RGB(RED));
    GLXPixmap g = create_pm(dpy, NULL, a, NULL);
    new_texture();
    bind_pm(dpy, g, 0, NULL);
    pid_t p = helper_pid();
    struct sigaction sa = { .sa_handler = on_alarm, .sa_flags = SA_RESTART };
    sigaction(SIGALRM, &sa, NULL);
    struct itimerval it = { { 0, 500 }, { 0, 500 } };
    setitimer(ITIMER_REAL, &it, NULL);
    for (int i = 0; i < 300; i++) {
        fill(a, i % 2 ? RGB(GREEN) : RGB(BLUE), 0, 0, w, h);
        bind_pm(dpy, g, 0, NULL);
    }
    memset(&it, 0, sizeof(it));
    setitimer(ITIMER_REAL, &it, NULL);
    expect("last update", px(0, 0), GREEN);
    expect("same helper", (unsigned)helper_pid(), (unsigned)p);
}

/* Two unrelated contexts use the same texture names for different things. */
static void test_contexts(void) {
    Pixmap a = new_pixmap(64, 64, 24, RGB(RED));
    GLXPixmap g = create_pm(dpy, NULL, a, NULL);
    GLuint first = new_texture();
    bind_pm(dpy, g, 0, NULL);
    GLXContext other = glXCreateContext(dpy, vi, NULL, True);
    glXMakeCurrent(dpy, win, other);
    GLuint t[8];
    unsigned pixels[64 * 64];
    memset(pixels, 0x55, sizeof(pixels));
    glGenTextures(8, t);
    for (int i = 0; i < 8; i++) {
        glBindTexture(GL_TEXTURE_2D, t[i]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 64, 64, 0, GL_BGRA, GL_UNSIGNED_BYTE, pixels);
    }
    glBindTexture(GL_TEXTURE_2D, t[7]);
    bind_pm(dpy, g, 0, NULL);
    expect("bind in the second context", px(0, 0), RED);
    glXMakeCurrent(dpy, win, ctx);
    glBindTexture(GL_TEXTURE_2D, first);
    fill(a, RGB(GREEN), 0, 0, 64, 64);
    bind_pm(dpy, g, 0, NULL);
    expect("back in the first context", px(0, 0), GREEN);
    glXMakeCurrent(dpy, win, other);
    destroy_pm(dpy, g);
    int alive = 0;
    for (int i = 0; i < 8; i++) alive += glIsTexture(t[i]);
    expect("the application's textures survive", (unsigned)alive, 8);

    /* a context that goes away takes its objects along */
    void (*destroy_ctx)(Display *, GLXContext) = gpa("glXDestroyContext");
    g = create_pm(dpy, NULL, a, NULL);
    glBindTexture(GL_TEXTURE_2D, t[0]);
    bind_pm(dpy, g, 0, NULL);
    glXMakeCurrent(dpy, win, ctx);
    destroy_ctx(dpy, other);
    glBindTexture(GL_TEXTURE_2D, first);
    bind_pm(dpy, g, 0, NULL);
    expect("after the other context was destroyed", px(0, 0), GREEN);
}

/* Contexts that share objects: what we created in one that goes away must be
 * freed while the others live on. */
static int textures_alive(void) {
    int n = 0;
    for (GLuint i = 1; i < 4096; i++) n += glIsTexture(i);
    return n;
}

static void test_shared(void) {
    GLXContext (*create_ctx)(Display *, XVisualInfo *, GLXContext, Bool) = gpa("glXCreateContext");
    void (*destroy_ctx)(Display *, GLXContext) = gpa("glXDestroyContext");
    Pixmap a = new_pixmap(64, 64, 24, RGB(RED));
    int before = textures_alive();
    for (int i = 0; i < 10; i++) {
        GLXPixmap g = create_pm(dpy, NULL, a, NULL);
        GLXContext other = create_ctx(dpy, vi, ctx, True);
        glXMakeCurrent(dpy, win, other);
        GLuint t = new_texture();
        bind_pm(dpy, g, 0, NULL);
        expect("bind in a shared context", px(0, 0), RED);
        glDeleteTextures(1, &t);
        glXMakeCurrent(dpy, i % 2 ? win : None, i % 2 ? ctx : NULL);
        destroy_ctx(dpy, other);
        glXMakeCurrent(dpy, win, ctx);
        destroy_pm(dpy, g);
    }
    /* what was freed with no context current goes at the next bind */
    GLXPixmap g = create_pm(dpy, NULL, a, NULL);
    GLuint t = new_texture();
    bind_pm(dpy, g, 0, NULL);
    destroy_pm(dpy, g);
    glDeleteTextures(1, &t);
    expect("no textures left behind", (unsigned)textures_alive(), (unsigned)before);
}

/* Many pixmaps alive at the same time. */
static void test_many(void) {
    for (int i = 0; i < 300; i++) {
        GLXPixmap g = create_pm(dpy, NULL, new_pixmap(16, 16, 24, RGB(RED)), NULL);
        if (!g) { expect("pixmap accepted", 0, 1); return; }
        GLuint t = new_texture();
        bind_pm(dpy, g, 0, NULL);
        expect("pixmap copied", px(0, 0), RED);
        glDeleteTextures(1, &t);
        if (failed) return;
    }
}

/* An immutable texture of another format: glCopyImageSubData refuses it. */
static void test_blit(void) {
    GLXPixmap g = create_pm(dpy, NULL, new_pixmap(64, 64, 24, RGB(RED)), NULL);
    new_texture();
    glTexStorage2D(GL_TEXTURE_2D, 1, GL_RGB8, 64, 64);
    bind_pm(dpy, g, 0, NULL);
    expect("copied by a blit", px(0, 0), RED);
}

static void test_depth30(void) {
    int n = 0, found = 0;
    int *depths = XListDepths(dpy, vi->screen, &n);
    for (int i = 0; i < n; i++) found |= depths[i] == 30;
    if (depths) XFree(depths);
    if (!found) { puts("skipped: this X server has no 30-bit pixmaps"); return; }
    GLXPixmap g = create_pm(dpy, NULL, new_pixmap(64, 64, 30, 0x3FF00000), NULL);
    new_texture();
    bind_pm(dpy, g, 0, NULL);
    expect("30-bit pixmap", px(0, 0), RED);
}

/* tests/flaky-helper.c refuses the first setup: it must be tried again. */
static void test_retry(void) {
    GLXPixmap g = create_pm(dpy, NULL, new_pixmap(64, 64, 24, RGB(RED)), NULL);
    new_texture();
    bind_pm(dpy, g, 0, NULL);
    expect("refused at first", px(0, 0), 1);
    usleep(1200000);
    bind_pm(dpy, g, 0, NULL);
    expect("copied later", px(0, 0), RED);
}

/* More pixmap sizes than cached buffers, and pixel store state that would
 * break an upload. */
static void test_sizes(void) {
    for (int i = 0; i < 40; i++) {
        Pixmap a = new_pixmap(64 + i, 64, 24, RGB(RED));
        GLXPixmap g = create_pm(dpy, NULL, a, NULL);
        GLuint t = new_texture();
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 7);
        bind_pm(dpy, g, 0, NULL);
        GLint row = 0;
        glGetIntegerv(GL_UNPACK_ROW_LENGTH, &row);
        expect("pixel store state restored", (unsigned)row, 7);
        expect("new size", px(63 + i, 63), RED);
        destroy_pm(dpy, g);
        XFreePixmap(dpy, a);
        glDeleteTextures(1, &t);
    }
}

/* Unsupported depth: nothing is copied, and nothing crashes. */
static void test_depth8(void) {
    GLXPixmap g = create_pm(dpy, NULL, new_pixmap(8192, 8192, 8, 0x55), NULL);
    new_texture();
    bind_pm(dpy, g, 0, NULL);
    expect("no texture", px(0, 0), 1);
}

int main(int argc, char **argv) {
    static const struct { const char *name; void (*run)(void); } tests[] = {
        { "copy", test_copy }, { "alpha", test_alpha }, { "skip", test_skip }, { "thread", test_thread },
        { "restart", test_restart }, { "signals", test_signals }, { "contexts", test_contexts },
        { "sizes", test_sizes }, { "depth8", test_depth8 },
        { "shared", test_shared }, { "many", test_many }, { "blit", test_blit },
        { "depth30", test_depth30 }, { "retry", test_retry },
    };
    for (size_t i = 0; argc > 1 && i < sizeof(tests) / sizeof(tests[0]); i++) {
        if (strcmp(argv[1], tests[i].name) != 0) continue;
        setup();
        tests[i].run();
        return failed;
    }
    fprintf(stderr, "unknown test\n");
    return 2;
}
