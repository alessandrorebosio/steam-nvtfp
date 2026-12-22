/*
 * steamwebhelper-nv-tfp-vk.so
 *
 * Emulates GLX_EXT_texture_from_pixmap for the main steamwebhelper process on
 * NVIDIA + Xwayland without copying pixels through the CPU. shim-gpu.c
 * explains how.
 *
 * If the GPU path does not work for a pixmap, it falls back to the original
 * CPU copy (XShmGetImage) unless NVTFP_NO_CPU=1. See README.md for the
 * environment variables and shim.h for the other source files.
 *
 * Only active in the main steamwebhelper process (no --type= argument).
 *
 * Based on the CPU shim by kjvkjvop-lang, with the glXDestroyGLXPixmap
 * lifecycle fix by 60plus (ValveSoftware/steam-for-linux#13372). The
 * pass-through hooks, the fake-pixmap table and the CPU fallback come from
 * that code; the XDamage tracking and the GPU path are new.
 */
#include "shim.h"
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define EXPORT __attribute__((visibility("default")))

/* ---------------- activation ---------------- */
int is_main;    /* not static: read by the dlsym entry stub written in assembly */

static int has_type_arg(void) {
    FILE *f = fopen("/proc/self/cmdline", "re");
    if (!f) return 0;
    char *arg = NULL;
    size_t cap = 0;
    int found = 0;
    while (!found && getdelim(&arg, &cap, '\0', f) > 0)
        found = strncmp(arg, "--type=", 7) == 0;
    free(arg);
    fclose(f);
    return found;
}

/* Remove this library from LD_PRELOAD, so that processes started from here
 * (the game and everything it launches) no longer load it. */
static void scrub_ld_preload(void) {
    Dl_info di;
    if (!dladdr((void *)scrub_ld_preload, &di) || !di.dli_fname) return;
    const char *self = strrchr(di.dli_fname, '/');
    self = self ? self + 1 : di.dli_fname;
    const char *lp = getenv("LD_PRELOAD");
    if (!lp || !strstr(lp, self)) return;
    char *in = strdup(lp), *out = calloc(strlen(lp) + 1, 1);
    if (!in || !out) { free(in); free(out); return; }
    char *save = NULL;
    for (char *tok = strtok_r(in, ": ", &save); tok; tok = strtok_r(NULL, ": ", &save)) {
        const char *base = strrchr(tok, '/');
        base = base ? base + 1 : tok;
        if (strcmp(base, self) == 0) continue;
        if (*out) strcat(out, ":");
        strcat(out, tok);
    }
    if (*out) setenv("LD_PRELOAD", out, 1);
    else unsetenv("LD_PRELOAD");
    free(in);
    free(out);
}

__attribute__((constructor))
static void init_nv_tfp(void) {
    if (program_invocation_short_name && strcmp(program_invocation_short_name, "steamwebhelper") == 0) {
        is_main = !has_type_arg();
        return;
    }
    /* Steam sets SteamAppId/SteamGameId for games and their launch chain
     * (reaper, Proton, the runtime container). Nothing there needs this
     * library: drop it so the game itself starts without it. */
    if (env_set("SteamAppId") || env_set("SteamGameId"))
        scrub_ld_preload();
}

/* ---------------- the real GLX functions ---------------- */
static struct {
    const char *(*QueryExtensionsString)(Display *, int);
    GLXPixmap (*CreatePixmap)(Display *, GLXFBConfig, Pixmap, const int *);
    void (*DestroyPixmap)(Display *, GLXPixmap);
    void (*DestroyGLXPixmap)(Display *, GLXPixmap);
    GLXContext (*CreateContext)(Display *, XVisualInfo *, GLXContext, Bool);
    GLXContext (*CreateNewContext)(Display *, GLXFBConfig, int, GLXContext, Bool);
    GLXContext (*CreateContextAttribsARB)(Display *, GLXFBConfig, GLXContext, Bool, const int *);
    void (*DestroyContext)(Display *, GLXContext);
    void (*QueryDrawable)(Display *, GLXDrawable, int, unsigned int *);
    void (*BindTexImageEXT)(Display *, GLXDrawable, int, const int *);
    void (*ReleaseTexImageEXT)(Display *, GLXDrawable, int);
    __GLXextFuncPtr (*GetProcAddress)(const GLubyte *);
    __GLXextFuncPtr (*GetProcAddressARB)(const GLubyte *);
} real;

/* Use the pointer found by the application, or look it up ourselves. */
#define REAL(fn) (real.fn ? real.fn : (real.fn = (__typeof__(real.fn))real_sym("glX" #fn)))

#define TFP_EXT "GLX_EXT_texture_from_pixmap"

/* If the driver supports the extension itself, stay out of the way. */
static int native_tfp(Display *dpy, int screen) {
    static int native = -1;
    if (native < 0) {
        const char *ext = REAL(QueryExtensionsString) ? real.QueryExtensionsString(dpy, screen) : NULL;
        if (!ext) return 0;
        native = strstr(ext, TFP_EXT) != NULL;
        if (native) logmsg("the driver supports " TFP_EXT ": nothing to do, this workaround can be removed");
    }
    return native;
}

/* ---------------- fake pixmaps ----------------
 * g_io serializes everything that talks to the X server, the helper or GL.
 * g_lock only protects the table, so that lookups never wait for a copy.
 * Entries change with both held; order: g_io, then g_lock. */
#define MAX_PM NVTFP_MAX_PIXMAPS
#define TEX_SLOTS 1024
static FakePixmap g_pms[MAX_PM];
static pthread_mutex_t g_io = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static GLXPixmap g_next_gp = 0x5f000001UL;     /* above every id the X server hands out */
/* which pixmap was last copied into each texture */
static struct { GLuint tex; GLXContext ctx; GLXPixmap gp; } g_tex_owner[TEX_SLOTS];

static FakePixmap *find_pm(GLXPixmap gp) {
    for (int i = 0; i < MAX_PM; i++) if (g_pms[i].in_use && g_pms[i].gp == gp) return &g_pms[i];
    return NULL;
}

static int is_fake(GLXPixmap gp, unsigned *w, unsigned *h) {
    pthread_mutex_lock(&g_lock);
    FakePixmap *s = find_pm(gp);
    if (s && w) { *w = s->w; *h = s->h; }
    pthread_mutex_unlock(&g_lock);
    return s != NULL;
}

static struct { unsigned long bind, skip, gpu, cpu, fail; double since; } st;

static void stats_tick(void) {
    if (!opt.stats) return;
    double now = now_s();
    if (st.since == 0) st.since = now;
    double secs = now - st.since;
    if (secs < 5) return;
    logmsg("last %.0f s: binds=%lu (%.0f/s) skip=%lu gpu=%lu cpu=%lu fail=%lu",
           secs, st.bind, (double)st.bind / secs, st.skip, st.gpu, st.cpu, st.fail);
    memset(&st, 0, sizeof(st));
    st.since = now;
}

/* ---------------- GLX entry points ---------------- */
EXPORT const char *glXQueryExtensionsString(Display *dpy, int screen) {
    const char *orig = REAL(QueryExtensionsString) ? real.QueryExtensionsString(dpy, screen) : NULL;
    if (!is_main || !orig || native_tfp(dpy, screen)) return orig;
    init_libs();
    if (!gpu_usable() && !cpu_usable()) {
        static int logged;
        if (!logged++) logmsg("neither the GPU nor the CPU copy can work here: extension not advertised");
        return orig;                /* Steam falls back to its own compositor */
    }
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    static char *patched;           /* kept forever: the caller may hold on to it */
    pthread_mutex_lock(&lock);
    if (!patched && asprintf(&patched, "%s " TFP_EXT, orig) < 0) patched = NULL;
    pthread_mutex_unlock(&lock);
    return patched ? patched : orig;
}

static GLXPixmap my_glXCreatePixmap(Display *dpy, GLXFBConfig cfg, Pixmap pm, const int *attr) {
    init_libs();
    if (!have.x11 || native_tfp(dpy, p_XDefaultScreen(dpy)))
        return REAL(CreatePixmap) ? real.CreatePixmap(dpy, cfg, pm, attr) : 0;
    if (!pm) return 0;
    p_XSync(dpy, False);            /* the pixmap must exist before our connection asks for it */

    GLXPixmap gp = 0;
    pthread_mutex_lock(&g_io);
    PrivDpy *pd = priv_dpy(dpy);
    if (pd) {
        Window root;
        int x, y;
        unsigned w = 0, h = 0, bw, depth = 0;
        guard_begin();
        int ok = p_XGetGeometry(pd->dpy, pm, &root, &x, &y, &w, &h, &bw, &depth);
        if (guard_end(pd)) ok = 0;
        FakePixmap *s = NULL;
        for (int i = 0; i < MAX_PM && !s; i++) if (!g_pms[i].in_use) s = &g_pms[i];
        if (!ok || !w || !h) logmsg("cannot read the size of pixmap 0x%lx", pm);
        else if (!s) logmsg("more than %d pixmaps in use: pixmap 0x%lx refused", MAX_PM, pm);
        if (ok && w && h && s) {
            Damage dmg = damage_create(pd, pm);
            pthread_mutex_lock(&g_lock);
            *s = (FakePixmap){ .in_use = 1, .gp = g_next_gp++, .pm = pm, .w = w, .h = h, .d = depth,
                               .dpy = dpy, .pd = pd, .damage = dmg };
            gp = s->gp;
            pthread_mutex_unlock(&g_lock);
        }
    }
    pthread_mutex_unlock(&g_io);
    return gp;
}

/* Lifecycle fix (60plus, steam-for-linux#13372): Steam also frees pixmaps
 * through glXDestroyGLXPixmap. Free only our own fake handles and forward
 * every other handle to the real implementation. */
static int free_fake(GLXPixmap gp) {
    if (!is_fake(gp, NULL, NULL)) return 0;
    pthread_mutex_lock(&g_io);
    FakePixmap *s = find_pm(gp);
    if (s) {
        gpu_free(s);
        damage_destroy(s->pd, s->damage);
        pthread_mutex_lock(&g_lock);
        s->in_use = 0;
        pthread_mutex_unlock(&g_lock);
    }
    pthread_mutex_unlock(&g_io);
    return 1;
}

static void my_glXDestroyPixmap(Display *dpy, GLXPixmap gp) {
    if (!free_fake(gp) && REAL(DestroyPixmap)) real.DestroyPixmap(dpy, gp);
}

static void my_glXDestroyGLXPixmap(Display *dpy, GLXPixmap gp) {
    if (!free_fake(gp) && REAL(DestroyGLXPixmap)) real.DestroyGLXPixmap(dpy, gp);
}

/* Contexts created with a share list own GL objects together with it. */
static GLXContext context_created(GLXContext ctx, GLXContext share) {
    if (ctx) {
        pthread_mutex_lock(&g_io);
        gpu_context_created(ctx, share);
        pthread_mutex_unlock(&g_io);
    }
    return ctx;
}

static GLXContext my_glXCreateContext(Display *dpy, XVisualInfo *vis, GLXContext share, Bool direct) {
    return context_created(REAL(CreateContext) ? real.CreateContext(dpy, vis, share, direct) : NULL, share);
}

static GLXContext my_glXCreateNewContext(Display *dpy, GLXFBConfig cfg, int type, GLXContext share, Bool direct) {
    return context_created(REAL(CreateNewContext) ? real.CreateNewContext(dpy, cfg, type, share, direct) : NULL, share);
}

static GLXContext my_glXCreateContextAttribsARB(Display *dpy, GLXFBConfig cfg, GLXContext share, Bool direct, const int *attr) {
    return context_created(real.CreateContextAttribsARB ?
                           real.CreateContextAttribsARB(dpy, cfg, share, direct, attr) : NULL, share);
}

/* A later context may get the same address: forget everything tied to it. */
static void my_glXDestroyContext(Display *dpy, GLXContext ctx) {
    if (ctx) {
        pthread_mutex_lock(&g_io);
        for (int i = 0; i < MAX_PM; i++) {
            FakePixmap *s = &g_pms[i];
            if (!s->in_use) continue;
            if (s->last_ctx == ctx) { s->last_ctx = NULL; s->last_tex = 0; }
            if (s->gl_ctx == ctx) gpu_free(s);
        }
        for (int i = 0; i < TEX_SLOTS; i++) if (g_tex_owner[i].ctx == ctx) g_tex_owner[i].ctx = NULL;
        gpu_context_destroyed(ctx);
        pthread_mutex_unlock(&g_io);
    }
    if (REAL(DestroyContext)) real.DestroyContext(dpy, ctx);
}

static void my_glXQueryDrawable(Display *dpy, GLXDrawable draw, int attr, unsigned int *val) {
    unsigned w = 0, h = 0;
    if (!is_fake(draw, &w, &h)) {
        if (REAL(QueryDrawable)) real.QueryDrawable(dpy, draw, attr, val);
        return;
    }
    if (!val) return;
    switch (attr) {
    case GLX_WIDTH:              *val = w; break;
    case GLX_HEIGHT:             *val = h; break;
    case GLX_TEXTURE_FORMAT_EXT: *val = GLX_TEXTURE_FORMAT_RGBA_EXT; break;
    case GLX_TEXTURE_TARGET_EXT: *val = GLX_TEXTURE_2D_EXT; break;
    default:                     *val = 0; break;   /* includes GLX_Y_INVERTED_EXT */
    }
}

/* Copy the pixmap into the texture bound in the current context. */
static void bind_fake(FakePixmap *s) {
    GLXContext ctx = p_glXGetCurrentContext();
    if (!ctx) return;
    gpu_context_current(ctx);
    st.bind++;

    GLint cur_w = 0, cur_h = 0, bound = 0;
    p_glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound);
    if (!bound) return;
    GLuint tex = (GLuint)bound;
    p_glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &cur_w);
    p_glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &cur_h);
    int size_ok = (unsigned)cur_w == s->w && (unsigned)cur_h == s->h;
    __typeof__(&g_tex_owner[0]) owner = &g_tex_owner[tex % TEX_SLOTS];
    int tex_ok = s->last_tex == tex && s->last_ctx == ctx &&
                 owner->tex == tex && owner->ctx == ctx && owner->gp == s->gp;

    int changed = damage_take(s->pd, s->damage);
    if (size_ok && tex_ok && !changed) { st.skip++; return; }

    enum CopyResult r = gpu_copy(s, ctx, tex, size_ok);
    if (r == COPY_OK || r == COPY_LATE) st.gpu++;
    else {
        int gpu_failed = r == COPY_FAILED;
        if (!opt.no_cpu) r = cpu_copy(s, size_ok);
        if (r == COPY_OK) st.cpu++;
        else st.fail++;
        /* once per pixmap: binds come many times per second */
        if ((gpu_failed || r != COPY_OK) && !s->logged) {
            s->logged = 1;
            logmsg("pixmap 0x%lx (%ux%u, depth %u): %s", s->pm, s->w, s->h, s->d,
                   r == COPY_OK ? "GPU copy failed, using the CPU" : "copy failed");
        }
    }
    int done = r == COPY_OK;
    s->last_tex = done ? tex : 0;
    s->last_ctx = done ? ctx : NULL;
    owner->tex = tex; owner->ctx = ctx; owner->gp = done ? s->gp : 0;
}

static void my_glXBindTexImageEXT(Display *dpy, GLXDrawable draw, int buf, const int *attr) {
    init_libs();
    if (!is_fake(draw, NULL, NULL)) {
        if (native_tfp(dpy, 0) && REAL(BindTexImageEXT)) real.BindTexImageEXT(dpy, draw, buf, attr);
        return;
    }
    if (!have.gl_core) return;
    pthread_mutex_lock(&g_io);
    FakePixmap *s = find_pm(draw);
    if (s) bind_fake(s);
    stats_tick();
    pthread_mutex_unlock(&g_io);
}

static void my_glXReleaseTexImageEXT(Display *dpy, GLXDrawable draw, int buf) {
    if (is_fake(draw, NULL, NULL)) return;
    if (native_tfp(dpy, 0) && REAL(ReleaseTexImageEXT)) real.ReleaseTexImageEXT(dpy, draw, buf);
}

/* ---------------- symbol lookup ---------------- */

/* Replace the functions above; remember the real ones the application found. */
static void *hook_sym(const char *name, void *found) {
    if (!is_main || !name || strncmp(name, "glX", 3) != 0) return found;
#define HOOK(fn, mine) if (strcmp(name, "glX" #fn) == 0) { \
        if (found && found != (void *)mine) real.fn = (__typeof__(real.fn))found; \
        return (void *)mine; }
    HOOK(CreatePixmap, my_glXCreatePixmap)
    HOOK(DestroyPixmap, my_glXDestroyPixmap)
    HOOK(DestroyGLXPixmap, my_glXDestroyGLXPixmap)
    HOOK(CreateContext, my_glXCreateContext)
    HOOK(CreateNewContext, my_glXCreateNewContext)
    if (found) { HOOK(CreateContextAttribsARB, my_glXCreateContextAttribsARB) }
    HOOK(DestroyContext, my_glXDestroyContext)
    HOOK(BindTexImageEXT, my_glXBindTexImageEXT)
    HOOK(ReleaseTexImageEXT, my_glXReleaseTexImageEXT)
    HOOK(QueryExtensionsString, glXQueryExtensionsString)
    HOOK(QueryDrawable, my_glXQueryDrawable)
    return found;
}

EXPORT __GLXextFuncPtr glXGetProcAddressARB(const GLubyte *name) {
    void *p = REAL(GetProcAddressARB) ? (void *)real.GetProcAddressARB(name) : NULL;
    return (__GLXextFuncPtr)hook_sym((const char *)name, p);
}

EXPORT __GLXextFuncPtr glXGetProcAddress(const GLubyte *name) {
    void *p = REAL(GetProcAddress) ? (void *)real.GetProcAddress(name) : NULL;
    return (__GLXextFuncPtr)hook_sym((const char *)name, p);
}

/* dlsym() entry point.
 *
 * Outside the main steamwebhelper process (games, their launch chain, every
 * other child of Steam) this library must be invisible. A C wrapper is not:
 * glibc resolves dlsym(RTLD_NEXT, ...) relative to the return address of the
 * dlsym() call, which would then point into this library instead of the real
 * caller. A hook library loaded after this one (the Steam overlay, MangoHud)
 * would get its own function back and recurse until the stack overflows.
 * So the stub jumps (not calls) into the real dlsym(): the return address on
 * the stack is still the caller's, and glibc sees the true caller.
 *
 * Only lookups of GLX functions in the main steamwebhelper process, which must
 * be replaced, go through nvtfp_dlsym_glx() below. */
#ifndef __x86_64__
#error "steam-nvtfp supports x86-64 only (the dlsym() entry point is written in assembly)"
#endif

__asm__(
    ".text\n"
    ".globl dlsym\n"
    ".type dlsym, @function\n"
    "dlsym:\n"
    "    cmpl $0, is_main(%rip)\n"
    "    je 2f\n"
    "    pushq %rdi\n"
    "    pushq %rsi\n"
    "    subq $8, %rsp\n"          /* keep the stack 16-byte aligned for the call */
    "    call nvtfp_wants\n"
    "    addq $8, %rsp\n"
    "    popq %rsi\n"
    "    popq %rdi\n"
    "    testl %eax, %eax\n"
    "    jnz nvtfp_dlsym_glx\n"
    "2:  movq orig_dlsym(%rip), %rax\n"
    "    testq %rax, %rax\n"
    "    jnz 1f\n"
    "    pushq %rdi\n"
    "    pushq %rsi\n"
    "    subq $8, %rsp\n"
    "    call init_orig\n"
    "    addq $8, %rsp\n"
    "    popq %rsi\n"
    "    popq %rdi\n"
    "    movq orig_dlsym(%rip), %rax\n"
    "1:  jmp *%rax\n"
    ".size dlsym, .-dlsym\n");

/* A hook library asking for the next definition wants the one after itself. */
int nvtfp_wants(void *handle, const char *symbol) {
    return handle != RTLD_NEXT && symbol && strncmp(symbol, "glX", 3) == 0;
}

void *nvtfp_dlsym_glx(void *handle, const char *symbol) {
    init_orig();
    void *p = orig_dlsym(handle, symbol);
    if (!p) return p;
    if (strcmp(symbol, "glXGetProcAddressARB") == 0) {
        if (p != (void *)glXGetProcAddressARB) real.GetProcAddressARB = (__typeof__(real.GetProcAddressARB))p;
        return (void *)glXGetProcAddressARB;
    }
    if (strcmp(symbol, "glXGetProcAddress") == 0) {
        if (p != (void *)glXGetProcAddress) real.GetProcAddress = (__typeof__(real.GetProcAddress))p;
        return (void *)glXGetProcAddress;
    }
    return hook_sym(symbol, p);
}
