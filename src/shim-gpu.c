/* shim-gpu.c - GPU path, through the nvtfp-helper process.
 *
 * NVIDIA's GLX and EGL cannot both be current in one process, and Vulkan
 * cannot import Xwayland's compressed pixmaps. A separate helper process
 * (nvtfp-helper, next to this library) imports the pixmap's dma-buf with EGL
 * and blits it on the GPU into an RGBA8 image whose memory it shares with us
 * through an opaque fd. Here we only import that memory into Steam's GLX
 * context and do a GPU->GPU glCopyImageSubData into the bound texture.
 *
 * Called with g_io held. */
#include "shim.h"
#include <dlfcn.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>

extern char **environ;

/* ---------------- helper process ---------------- */
#define HELPER_TIMEOUT 2.0          /* s, for one reply */
#define HELPER_HELLO_TIMEOUT 5.0    /* s, for EGL and Vulkan to start */
#define HELPER_MAX_FAILURES 6       /* in a row */
#define HELPER_HEALTHY 60.0         /* s; running this long clears earlier failures */

static int h_sock = -1;             /* >= 0: started */
static int h_ready;                 /* it said hello */
static pid_t h_pid = -1;
static pid_t h_zombie = -1;         /* killed, not reaped yet */
static unsigned h_gen;              /* instance number, 0 = never started */
static int h_failures;
static double h_started, h_retry_at;

static void helper_reap(void) {
    if (h_zombie > 0 && waitpid(h_zombie, NULL, WNOHANG) != 0) h_zombie = -1;
}

/* The first failure is retried at once, later ones after 1, 2, 4... s. */
static void helper_failed(const char *why) {
    double now = now_s();
    if (h_sock >= 0 && now - h_started > HELPER_HEALTHY) h_failures = 0;
    h_failures++;
    h_retry_at = h_failures > 1 ? now + (double)(1 << (h_failures - 2)) : now;
    if (h_sock >= 0) close(h_sock);
    h_sock = -1;
    h_ready = 0;
    if (h_pid > 0) {
        helper_reap();
        kill(h_pid, SIGKILL);       /* it holds no state worth saving */
        h_zombie = h_pid;
        h_pid = -1;
        helper_reap();
    }
    logmsg("helper: %s (failure %d of %d)%s", why, h_failures, HELPER_MAX_FAILURES,
           h_failures >= HELPER_MAX_FAILURES ? ": GPU path disabled" : "");
}

static int helper_recv(NvtfpRep *r, int *fd, double timeout) {
    double deadline = now_s() + timeout;
    struct pollfd pfd = { .fd = h_sock, .events = POLLIN };
    for (;;) {
        double left = deadline - now_s();
        int n = poll(&pfd, 1, left > 0 ? (int)(left * 1000) + 1 : 0);
        if (n > 0) return nvtfp_recv(h_sock, r, sizeof(*r), fd);
        if (n == 0 || errno != EINTR) return 0;
    }
}

static int helper_path(char *path, size_t size) {
    const char *env = getenv("NVTFP_HELPER");
    if (env && *env) return snprintf(path, size, "%s", env) < (int)size;
    Dl_info di;
    if (!dladdr((void *)helper_path, &di) || !di.dli_fname) return 0;
    const char *slash = strrchr(di.dli_fname, '/');
    if (!slash) return 0;
    return snprintf(path, size, "%.*s/nvtfp-helper", (int)(slash - di.dli_fname), di.dli_fname) < (int)size;
}

/* Environment for the helper: no preloads, no implicit Vulkan layers
 * (overlays, Gamescope WSI), and the GPU Steam renders on. The strings
 * belong to environ, except the ones passed in. */
static char **helper_env(char *uuid_var) {
    int n = 0, k = 0;
    while (environ[n]) n++;
    char **envp = calloc((size_t)n + 3, sizeof(char *));
    if (!envp) return NULL;
    static char no_layers[] = "VK_LOADER_LAYERS_DISABLE=~implicit~";
    static const char *const drop[] = { "LD_PRELOAD=", "VK_LOADER_LAYERS_DISABLE=", NVTFP_UUID_ENV "=" };
    for (int i = 0; i < n; i++) {
        int keep = 1;
        for (int j = 0; j < 3; j++) if (strncmp(environ[i], drop[j], strlen(drop[j])) == 0) keep = 0;
        if (keep) envp[k++] = environ[i];
    }
    envp[k++] = no_layers;
    if (uuid_var) envp[k++] = uuid_var;
    return envp;
}

static int helper_spawn(void) {
    char path[4096];
    if (!helper_path(path, sizeof(path))) return 0;

    char uuid_var[sizeof(NVTFP_UUID_ENV "=") + 2 * NVTFP_UUID_SIZE] = "";
    if (p_glGetUnsignedBytei_vEXT) {
        GLubyte uuid[NVTFP_UUID_SIZE] = { 0 };
        gl_clear_errors();
        p_glGetUnsignedBytei_vEXT(GL_DEVICE_UUID_EXT, 0, uuid);
        if (p_glGetError() == GL_NO_ERROR) {
            int len = sprintf(uuid_var, "%s=", NVTFP_UUID_ENV);
            for (int i = 0; i < NVTFP_UUID_SIZE; i++) len += sprintf(uuid_var + len, "%02x", uuid[i]);
        }
    }

    int sv[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, sv) != 0) return 0;
    char **envp = helper_env(*uuid_var ? uuid_var : NULL);
    int rc = -1;
    if (envp) {
        posix_spawn_file_actions_t fa;
        posix_spawnattr_t at;
        sigset_t none, all;
        sigemptyset(&none);
        sigfillset(&all);
        posix_spawn_file_actions_init(&fa);
        posix_spawn_file_actions_adddup2(&fa, sv[1], NVTFP_SOCK_FD);
        posix_spawnattr_init(&at);
        posix_spawnattr_setsigmask(&at, &none);
        posix_spawnattr_setsigdefault(&at, &all);
        posix_spawnattr_setflags(&at, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF);
        char *argv[] = { "nvtfp-helper", NULL };
        rc = posix_spawn(&h_pid, path, &fa, &at, argv, envp);
        posix_spawnattr_destroy(&at);
        posix_spawn_file_actions_destroy(&fa);
        free(envp);
    }
    close(sv[1]);
    if (rc != 0) { close(sv[0]); h_pid = -1; logmsg("cannot run %s", path); return 0; }
    h_sock = sv[0];
    h_gen++;
    h_started = now_s();
    return 1;
}

/* Make sure the helper runs. COPY_UNAVAILABLE: it is still starting. While
 * the CPU copy can step in, Steam's thread does not wait for it. */
static enum CopyResult helper_start(void) {
    if (h_ready) return COPY_OK;
    if (h_sock < 0) {
        helper_reap();
        if (h_failures >= HELPER_MAX_FAILURES || now_s() < h_retry_at) return COPY_FAILED;
        if (!helper_spawn()) { helper_failed("cannot start"); return COPY_FAILED; }
    }
    double left = h_started + HELPER_HELLO_TIMEOUT - now_s();
    if (cpu_usable() && left > 0) {
        struct pollfd pfd = { .fd = h_sock, .events = POLLIN };
        if (poll(&pfd, 1, 0) <= 0) return COPY_UNAVAILABLE;
    }
    NvtfpRep hello;
    int fd = -1;
    if (!helper_recv(&hello, &fd, left) || hello.status != NVTFP_OK) {
        helper_failed("did not start");
        return COPY_FAILED;
    }
    if (fd >= 0) close(fd);
    if (hello.size != NVTFP_PROTO_VERSION) {
        helper_failed("wrong version, restart Steam or reinstall");
        return COPY_FAILED;
    }
    h_ready = 1;
    logmsg("GPU helper ready");
    return COPY_OK;
}

/* Send a request (taking ownership of fd_send, if any) and wait for the reply. */
static int helper_call(const NvtfpReq *q, int fd_send, NvtfpRep *r, int *fd_recv) {
    int fd = -1;
    int ok = h_sock >= 0 && nvtfp_send(h_sock, q, sizeof(*q), fd_send);
    if (fd_send >= 0) close(fd_send);
    if (h_sock < 0) return 0;
    if (!ok || !helper_recv(r, &fd, HELPER_TIMEOUT)) { helper_failed("no reply"); return 0; }
    if (fd_recv) *fd_recv = fd;
    else if (fd >= 0) close(fd);
    return 1;
}

/* ---------------- GL objects in Steam's contexts ---------------- */

/* Objects can only be deleted while their context is current. What is freed
 * at any other time waits here until it is. */
#define MAX_ORPHANS 256
typedef struct { unsigned group; GLuint tex, mem; GLsync sync; } GlObjects;
static GlObjects g_orphans[MAX_ORPHANS];    /* group 0 = free */

/* Contexts that share objects have the same group. The objects live as long
 * as any context of the group, and any of them can delete them. */
static struct CtxGroup { GLXContext ctx; unsigned group; } *g_ctxs;
static size_t g_nctxs;

static struct CtxGroup *ctx_find(GLXContext ctx) {
    for (size_t i = 0; i < g_nctxs; i++) if (g_ctxs[i].ctx == ctx) return &g_ctxs[i];
    return NULL;
}

/* Group of a context, a new one if we did not see its creation. 0: no memory. */
static unsigned ctx_group(GLXContext ctx) {
    static unsigned next = 1;
    struct CtxGroup *c = ctx_find(ctx);
    if (c) return c->group;
    c = realloc(g_ctxs, (g_nctxs + 1) * sizeof(*c));
    if (!c) return 0;
    g_ctxs = c;
    g_ctxs[g_nctxs++] = (struct CtxGroup){ ctx, next };
    return next++;
}

void gpu_context_created(GLXContext ctx, GLXContext share) {
    unsigned group = share ? ctx_group(share) : 0;
    ctx_group(ctx);
    struct CtxGroup *c = ctx_find(ctx);
    if (c && group) c->group = group;
}

static int g_norphans;

static void gl_objects_delete(const GlObjects *o) {
    if (o->sync) p_glDeleteSync(o->sync);
    if (o->tex) p_glDeleteTextures(1, &o->tex);
    if (o->mem) p_glDeleteMemoryObjectsEXT(1, &o->mem);
}

static void gl_objects_release(FakePixmap *s) {
    GLXContext cur = p_glXGetCurrentContext(), ctx = s->gl_ctx;
    GlObjects o = { ctx ? ctx_group(ctx) : 0, s->gl_tex, s->gl_mem, s->gl_sync };
    s->gl_ctx = NULL; s->gl_tex = s->gl_mem = 0; s->gl_sync = NULL;
    if (!ctx) return;
    if (cur == ctx || (cur && o.group && ctx_group(cur) == o.group)) { gl_objects_delete(&o); return; }
    for (int i = 0; i < MAX_ORPHANS && o.group; i++)
        if (!g_orphans[i].group) { g_orphans[i] = o; g_norphans++; return; }
    logmsg("too many GL objects waiting for their context: some memory is lost");
}

void gpu_context_current(GLXContext ctx) {
    if (!g_norphans) return;
    unsigned group = ctx_group(ctx);
    for (int i = 0; i < MAX_ORPHANS && group; i++) {
        if (g_orphans[i].group != group) continue;
        gl_objects_delete(&g_orphans[i]);
        g_orphans[i].group = 0;
        g_norphans--;
    }
}

void gpu_context_destroyed(GLXContext ctx) {
    struct CtxGroup *c = ctx_find(ctx);
    if (!c) return;
    unsigned group = c->group;
    *c = g_ctxs[--g_nctxs];
    for (size_t i = 0; i < g_nctxs; i++) if (g_ctxs[i].group == group) return;
    /* the last context of the group: the driver frees its objects */
    for (int i = 0; i < MAX_ORPHANS; i++)
        if (g_orphans[i].group == group) { g_orphans[i].group = 0; g_norphans--; }
}

void gpu_free(FakePixmap *s) {
    if (s->gpu_state != GPU_READY) return;
    if (h_sock >= 0 && s->helper_gen == h_gen) {
        NvtfpReq q = { .op = NVTFP_OP_FREE, .id = (uint32_t)s->gp };
        NvtfpRep r;
        helper_call(&q, -1, &r, NULL);
    }
    gl_objects_release(s);
    s->gpu_state = GPU_UNTRIED;
}

/* ---------------- setup and copy ---------------- */

/* This pixmap cannot use the GPU path. */
static enum CopyResult unsupported(FakePixmap *s) {
    s->gpu_state = GPU_UNSUPPORTED;
    return COPY_FAILED;
}

/* Out of memory or similar: try again after 1, 2, 4... 32 s. */
static enum CopyResult retry_later(FakePixmap *s) {
    s->retry_at = now_s() + (double)(1 << s->retries);
    if (s->retries < 5) s->retries++;
    return COPY_FAILED;
}

/* COPY_OK: ready. COPY_UNAVAILABLE: the helper is still starting. */
static enum CopyResult gpu_setup(FakePixmap *s, GLXContext ctx) {
    enum CopyResult started = helper_start();
    if (started != COPY_OK) return started;

    xcb_connection_t *xc = p_XGetXCBConnection(s->pd->dpy);
    xcb_dri3_buffers_from_pixmap_reply_t *rp =
        p_xcb_dri3_buffers_from_pixmap_reply(xc, p_xcb_dri3_buffers_from_pixmap(xc, (xcb_pixmap_t)s->pm), NULL);
    if (!rp) { logmsg("DRI3: BuffersFromPixmap failed"); return unsupported(s); }
    int *fds = p_xcb_dri3_buffers_from_pixmap_reply_fds(xc, rp);
    if (rp->nfd != 1 || rp->bpp != 32 || rp->width != s->w || rp->height != s->h || !depth_ok(s->d)) {
        logmsg("DRI3: unsupported pixmap (%ux%u, depth %u, %u planes)", s->w, s->h, s->d, rp->nfd);
        for (int i = 0; i < rp->nfd; i++) close(fds[i]);
        free(rp);
        return unsupported(s);
    }
    NvtfpReq q = { .op = NVTFP_OP_SETUP, .id = (uint32_t)s->gp, .w = s->w, .h = s->h, .depth = s->d,
                   .stride = p_xcb_dri3_buffers_from_pixmap_strides(rp)[0],
                   .offset = p_xcb_dri3_buffers_from_pixmap_offsets(rp)[0], .modifier = rp->modifier };
    int dmabuf = fds[0], memfd = -1;
    free(rp);
    NvtfpRep r;
    if (!helper_call(&q, dmabuf, &r, &memfd)) return COPY_FAILED;
    if (r.status != NVTFP_OK || memfd < 0) {
        if (memfd >= 0) close(memfd);
        return r.status == NVTFP_RETRY ? retry_later(s) : unsupported(s);
    }

    /* Import the shared memory into Steam's GLX context; restore its binding. */
    s->helper_gen = h_gen;
    s->gl_ctx = ctx;
    s->gpu_state = GPU_READY;       /* from here on gpu_free() cleans up */
    GLint saved = 0, dedicated = GL_TRUE;
    gl_clear_errors();
    p_glGetIntegerv(GL_TEXTURE_BINDING_2D, &saved);
    p_glCreateMemoryObjectsEXT(1, &s->gl_mem);
    p_glMemoryObjectParameterivEXT(s->gl_mem, GL_DEDICATED_MEMORY_OBJECT_EXT, &dedicated);
    p_glImportMemoryFdEXT(s->gl_mem, r.size, GL_HANDLE_TYPE_OPAQUE_FD_EXT, memfd);
    GLenum err = p_glGetError();
    if (err != GL_NO_ERROR) close(memfd);   /* GL owns the fd only after a successful import */
    else {
        p_glGenTextures(1, &s->gl_tex);
        p_glBindTexture(GL_TEXTURE_2D, s->gl_tex);
        p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_TILING_EXT, GL_OPTIMAL_TILING_EXT);
        p_glTexStorageMem2DEXT(GL_TEXTURE_2D, 1, GL_RGBA8, (GLsizei)s->w, (GLsizei)s->h, s->gl_mem, 0);
        p_glBindTexture(GL_TEXTURE_2D, (GLuint)saved);
        err = p_glGetError();
    }
    if (err != GL_NO_ERROR) {
        logmsg("GLX: memory import failed (0x%x)", err);
        gpu_free(s);
        return err == GL_OUT_OF_MEMORY ? retry_later(s) : unsupported(s);
    }
    s->retries = 0;
    return COPY_OK;
}

/* GPU blit between two textures through temporary framebuffers, for targets
 * glCopyImageSubData refuses (e.g. textures that are not mipmap-complete).
 * Saves and restores every bit of Steam's state the blit depends on. */
static int blit_into(GLuint src, GLuint dst, int w, int h) {
    GLint rfb = 0, dfb = 0;
    GLuint fb[2] = { 0, 0 };
    p_glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &rfb);
    p_glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &dfb);
    GLboolean scissor = p_glIsEnabled(GL_SCISSOR_TEST), srgb = p_glIsEnabled(GL_FRAMEBUFFER_SRGB);
    if (scissor) p_glDisable(GL_SCISSOR_TEST);
    if (srgb) p_glDisable(GL_FRAMEBUFFER_SRGB);
    p_glGenFramebuffers(2, fb);
    p_glBindFramebuffer(GL_READ_FRAMEBUFFER, fb[0]);
    p_glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, src, 0);
    p_glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fb[1]);
    p_glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, dst, 0);
    p_glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    p_glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)rfb);
    p_glBindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)dfb);
    p_glDeleteFramebuffers(2, fb);
    if (scissor) p_glEnable(GL_SCISSOR_TEST);
    if (srgb) p_glEnable(GL_FRAMEBUFFER_SRGB);
    return p_glGetError() == GL_NO_ERROR;
}

static enum CopyResult copy_ready(FakePixmap *s, GLuint tex, int size_ok) {
    int late = 0;
    /* Steam's GL must be done reading the shared image from the previous copy. */
    if (s->gl_sync) {
        GLenum w = p_glClientWaitSync(s->gl_sync, GL_SYNC_FLUSH_COMMANDS_BIT, 100000000ULL);
        if (w == GL_TIMEOUT_EXPIRED) late = 1;
        p_glDeleteSync(s->gl_sync);
        s->gl_sync = NULL;
    }
    NvtfpReq q = { .op = NVTFP_OP_COPY, .id = (uint32_t)s->gp };
    NvtfpRep r;
    if (!helper_call(&q, -1, &r, NULL) || r.status != NVTFP_OK) return COPY_FAILED;   /* helper: pixmap -> shared image, finished */

    GLint ifmt = 0;
    if (size_ok) p_glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_INTERNAL_FORMAT, &ifmt);
    if (ifmt != GL_RGBA8) gl_tex_image(GL_RGBA8, (int)s->w, (int)s->h, GL_UNSIGNED_BYTE, NULL, 1);
    gl_clear_errors();
    p_glCopyImageSubData(s->gl_tex, GL_TEXTURE_2D, 0, 0, 0, 0, tex, GL_TEXTURE_2D, 0, 0, 0, 0,
                         (GLsizei)s->w, (GLsizei)s->h, 1);
    if (p_glGetError() != GL_NO_ERROR) {
        gl_clear_errors();
        if (!blit_into(s->gl_tex, tex, (int)s->w, (int)s->h)) return COPY_FAILED;
    }
    s->gl_sync = p_glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    return late || r.late ? COPY_LATE : COPY_OK;
}

int gpu_usable(void) { return !opt.no_gpu && have.x11 && have.dri3 && have.gl_gpu; }

enum CopyResult gpu_copy(FakePixmap *s, GLXContext ctx, GLuint tex, int size_ok) {
    if (!gpu_usable() || s->gpu_state == GPU_UNSUPPORTED) return COPY_UNAVAILABLE;
    if (s->gpu_state == GPU_UNTRIED && s->retry_at > now_s()) return COPY_UNAVAILABLE;
    /* Second attempt: the helper died and a new one can be started at once. */
    for (int attempt = 0; attempt < 2; attempt++) {
        if (s->gpu_state == GPU_READY && (s->gl_ctx != ctx || h_sock < 0 || s->helper_gen != h_gen))
            gpu_free(s);
        if (s->gpu_state == GPU_UNTRIED) {
            enum CopyResult r = gpu_setup(s, ctx);
            if (r == COPY_UNAVAILABLE) return r;
            if (r != COPY_OK) {
                if (h_ready) break;     /* the helper is fine, this pixmap is not */
                continue;
            }
        }
        enum CopyResult r = copy_ready(s, tex, size_ok);
        if (r != COPY_FAILED) return r;
        if (h_sock >= 0) break;     /* the helper is fine, the copy is not */
    }
    return COPY_FAILED;
}
