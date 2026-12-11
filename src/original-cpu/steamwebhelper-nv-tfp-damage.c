/*
 * steamwebhelper-nv-tfp-damage.c
 *
 * Intermediate CPU variant: same as steamwebhelper-nv-tfp.c, plus XDamage
 * tracking to skip unchanged pixmaps and copy only the damaged bounding box.
 *
 * Bridges GLX_EXT_texture_from_pixmap for Steam Big Picture main compositor
 * (CCompositorGLThread) on NVIDIA + Gamescope Xwayland without llvmpipe.
 *
 * - Non-steamwebhelper processes (games, Proton, Gamescope) and
 *   Chromium child processes (--type=gpu-process, --type=renderer) run
 *   completely untouched on native NVIDIA RTX 5060 Ti.
 * - Main steamwebhelper process keeps native NVIDIA OpenGL 4.5 for compositing
 *   and swaps GLX_EXT_texture_from_pixmap pixmap binding to cached XShmGetImage
 *   -> glTexSubImage2D/glTexImage2D uploads, eliminating opaque 24-bit popup
 *   black boxes on NVIDIA Xwayland without software rendering.
 *
 * Source: kjvkjvop-lang, ValveSoftware/steam-for-linux#13372 (2026-12-09),
 * with the glXDestroyGLXPixmap lifecycle fix by 60plus (2026-12-10).
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <time.h>
#include <unistd.h>

static int is_main = 0;

static int has_type_arg(void) {
    int fd = open("/proc/self/cmdline", O_RDONLY);
    if (fd < 0) return 0;
    char buf[4096];
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0) return 0;
    for (ssize_t i = 0; i < n; ) {
        const char *arg = buf + i;
        if (strncmp(arg, "--type=", 7) == 0) return 1;
        i += strlen(arg) + 1;
    }
    return 0;
}

__attribute__((constructor))
static void init_nv_tfp(void) {
    if (!program_invocation_short_name || strcmp(program_invocation_short_name, "steamwebhelper") != 0)
        return;
    is_main = !has_type_arg();
}

typedef struct {
    int width, height, xoffset, format;
    char *data;
    int byte_order, bitmap_unit, bitmap_bit_order, bitmap_pad, depth, bytes_per_line, bits_per_pixel;
    unsigned long red_mask, green_mask, blue_mask;
    void *obdata;
    struct {
        void *create_image;
        int (*destroy_image)(void*);
        void *get_pixel, *put_pixel, *sub_image, *add_pixel;
    } f;
} XImage;

typedef struct {
    unsigned long shmseg;
    int shmid;
    char *shmaddr;
    int readOnly;
} XShmSegmentInfo;

static void *(*orig_dlsym)(void*, const char*) = NULL;
static void *(*real_gpa)(const unsigned char*) = NULL;
static void *(*real_gpa_arb)(const unsigned char*) = NULL;
static const char *(*real_qes)(void*, int) = NULL;
static void (*real_qd)(void*, unsigned long, int, unsigned int*) = NULL;

static void (*p_glTexImage2D)(unsigned, int, int, int, int, int, unsigned, unsigned, const void*) = NULL;
static void (*p_glTexSubImage2D)(unsigned, int, int, int, int, int, unsigned, unsigned, const void*) = NULL;
static void (*p_glPixelStorei)(unsigned, int) = NULL;
static void (*p_glGetTexLevelParameteriv)(unsigned, int, unsigned, int*) = NULL;

static int (*p_XGetGeometry)(void*, unsigned long, unsigned long*, int*, int*, unsigned*, unsigned*, unsigned*, unsigned*) = NULL;
static XImage *(*p_XShmCreateImage)(void*, void*, unsigned, int, char*, XShmSegmentInfo*, unsigned, unsigned) = NULL;
static int (*p_XShmAttach)(void*, XShmSegmentInfo*) = NULL;
static int (*p_XShmGetImage)(void*, unsigned long, XImage*, int, int, unsigned long) = NULL;
static void *(*p_DefaultVisual)(void*, int) = NULL;
static int (*p_DefaultScreen)(void*) = NULL;
static int (*p_XSync)(void*, int) = NULL;
static void *(*p_XSetErrorHandler)(void*) = NULL;

/* --- XDamage extension (damage-tracking version) --- */
typedef unsigned long XID_;
typedef struct { short x, y; unsigned short width, height; } XRect_;

static void *(*p_XOpenDisplay)(const char*) = NULL;
static char *(*p_XDisplayString)(void*) = NULL;
static int (*p_XPending)(void*) = NULL;
static int (*p_XNextEvent)(void*, void*) = NULL;
static int (*p_XFree)(void*) = NULL;
static int (*p_XDamageQueryExtension)(void*, int*, int*) = NULL;
static XID_ (*p_XDamageCreate)(void*, XID_, int) = NULL;
static void (*p_XDamageDestroy)(void*, XID_) = NULL;
static void (*p_XDamageSubtract)(void*, XID_, XID_, XID_) = NULL;
static int (*p_XFixesQueryExtension)(void*, int*, int*) = NULL;
static XID_ (*p_XFixesCreateRegion)(void*, XRect_*, int) = NULL;
static XRect_ *(*p_XFixesFetchRegion)(void*, XID_, int*) = NULL;
static void (*p_glGetIntegerv)(unsigned, int*) = NULL;

static volatile int g_xerr = 0;
static int ignore_xerr(void *dpy, void *ev) { (void)dpy; (void)ev; g_xerr = 1; return 0; }

static void init_orig(void) {
    if (!orig_dlsym) {
        orig_dlsym = dlvsym(RTLD_NEXT, "dlsym", "GLIBC_2.2.5");
        if (!orig_dlsym) orig_dlsym = dlvsym(RTLD_NEXT, "dlsym", "GLIBC_2.34");
    }
}

static void init_xshm_and_gl(void) {
    static int done = 0;
    if (done) return;
    init_orig();
    void *lx11 = dlopen("libX11.so.6", RTLD_LAZY | RTLD_NOLOAD);
    if (!lx11) lx11 = dlopen("libX11.so.6", RTLD_LAZY);
    void *lxext = dlopen("libXext.so.6", RTLD_LAZY | RTLD_NOLOAD);
    if (!lxext) lxext = dlopen("libXext.so.6", RTLD_LAZY);
    void *lgl = dlopen("libGL.so.1", RTLD_LAZY | RTLD_NOLOAD);
    if (!lgl) lgl = dlopen("libGL.so.1", RTLD_LAZY);
    if (lx11) {
        p_XGetGeometry = orig_dlsym(lx11, "XGetGeometry");
        p_DefaultVisual = orig_dlsym(lx11, "XDefaultVisual");
        p_DefaultScreen = orig_dlsym(lx11, "XDefaultScreen");
        p_XSync = orig_dlsym(lx11, "XSync");
        p_XSetErrorHandler = orig_dlsym(lx11, "XSetErrorHandler");
    }
    if (lxext) {
        p_XShmCreateImage = orig_dlsym(lxext, "XShmCreateImage");
        p_XShmAttach = orig_dlsym(lxext, "XShmAttach");
        p_XShmGetImage = orig_dlsym(lxext, "XShmGetImage");
    }
    if (lgl) {
        p_glTexImage2D = orig_dlsym(lgl, "glTexImage2D");
        p_glTexSubImage2D = orig_dlsym(lgl, "glTexSubImage2D");
        p_glPixelStorei = orig_dlsym(lgl, "glPixelStorei");
        p_glGetTexLevelParameteriv = orig_dlsym(lgl, "glGetTexLevelParameteriv");
        p_glGetIntegerv = orig_dlsym(lgl, "glGetIntegerv");
    }
    if (lx11) {
        p_XOpenDisplay = orig_dlsym(lx11, "XOpenDisplay");
        p_XDisplayString = orig_dlsym(lx11, "XDisplayString");
        p_XPending = orig_dlsym(lx11, "XPending");
        p_XNextEvent = orig_dlsym(lx11, "XNextEvent");
        p_XFree = orig_dlsym(lx11, "XFree");
    }
    void *ldmg = dlopen("libXdamage.so.1", RTLD_LAZY);
    void *lfix = dlopen("libXfixes.so.3", RTLD_LAZY);
    if (ldmg) {
        p_XDamageQueryExtension = orig_dlsym(ldmg, "XDamageQueryExtension");
        p_XDamageCreate = orig_dlsym(ldmg, "XDamageCreate");
        p_XDamageDestroy = orig_dlsym(ldmg, "XDamageDestroy");
        p_XDamageSubtract = orig_dlsym(ldmg, "XDamageSubtract");
    }
    if (lfix) {
        p_XFixesQueryExtension = orig_dlsym(lfix, "XFixesQueryExtension");
        p_XFixesCreateRegion = orig_dlsym(lfix, "XFixesCreateRegion");
        p_XFixesFetchRegion = orig_dlsym(lfix, "XFixesFetchRegion");
    }
    done = 1;
}

typedef struct {
    unsigned w, h, d;
    void *dpy;
    XImage *img;
    XShmSegmentInfo shminfo;
    int shm_attached;
} ShmCache;

typedef struct {
    unsigned long gp;
    unsigned long pm;
    unsigned w, h, d;
    void *dpy;
    int in_use;
    XID_ damage;      /* 0 = no damage tracking, always full copy */
    int uploaded;     /* texture already holds a full copy of this pixmap */
    int last_tex;     /* GL texture name the last upload went into */
} FakeGlxPm;

#define MAX_SHM 16
#define MAX_PM 256
static ShmCache g_shm[MAX_SHM];
static FakeGlxPm g_pms[MAX_PM];
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static unsigned long g_next_gp = 0x5f000001UL;

/* Which fake pixmap was last uploaded into each GL texture name. */
#define TEX_SLOTS 1024
static struct { int tex; unsigned long gp; } g_tex_owner[TEX_SLOTS];

/* Private X connection used only for XDamage, so Steam's own event
 * queue never sees DamageNotify events. Guarded by g_lock. */
static void *g_ddpy = NULL;
static int g_damage_ok = -1;
static XID_ g_region = 0;

static void *guard_begin(void) {
    g_xerr = 0;
    return p_XSetErrorHandler ? p_XSetErrorHandler(ignore_xerr) : NULL;
}
static int guard_end(void *prev) {
    if (p_XSync && g_ddpy) p_XSync(g_ddpy, 0);
    if (p_XSetErrorHandler) p_XSetErrorHandler(prev);
    return g_xerr;
}

static int damage_init(void *dpy) {
    if (g_damage_ok != -1) return g_damage_ok;
    g_damage_ok = 0;
    if (getenv("NVTFP_NO_DAMAGE")) return 0;
    if (!p_XOpenDisplay || !p_XDamageQueryExtension || !p_XDamageCreate || !p_XDamageDestroy ||
        !p_XDamageSubtract || !p_XFixesQueryExtension || !p_XFixesCreateRegion ||
        !p_XFixesFetchRegion || !p_XPending || !p_XNextEvent || !p_XFree || !p_glGetIntegerv)
        return 0;
    const char *name = p_XDisplayString ? p_XDisplayString(dpy) : NULL;
    g_ddpy = p_XOpenDisplay(name);
    if (!g_ddpy) return 0;
    int ev = 0, er = 0;
    if (!p_XFixesQueryExtension(g_ddpy, &ev, &er)) return 0;
    if (!p_XDamageQueryExtension(g_ddpy, &ev, &er)) return 0;
    g_region = p_XFixesCreateRegion(g_ddpy, NULL, 0);
    if (!g_region) return 0;
    g_damage_ok = 1;
    return 1;
}

static void damage_drain(void) {
    char ev[256];
    while (p_XPending(g_ddpy) > 0) p_XNextEvent(g_ddpy, ev);
}

/* Optional stats on stderr every 5 s: NVTFP_STATS=1 */
static int g_stats = -1;
static unsigned long st_bind, st_skip, st_part, st_full;
static unsigned long long st_bytes;
static time_t st_last;
static void stats_tick(void) {
    if (g_stats == -1) g_stats = getenv("NVTFP_STATS") ? 1 : 0;
    if (!g_stats) return;
    time_t now = time(NULL);
    if (!st_last) st_last = now;
    if (now - st_last >= 5) {
        double secs = (double)(now - st_last);
        fprintf(stderr, "[nvtfp] damage=%d binds/s=%.0f skip=%lu partial=%lu full=%lu MB/s=%.1f\n",
                g_damage_ok, st_bind / secs, st_skip, st_part, st_full, st_bytes / secs / 1048576.0);
        st_bind = st_skip = st_part = st_full = 0; st_bytes = 0;
        st_last = now;
    }
}

static ShmCache *get_shm_for(void *dpy, unsigned w, unsigned h, unsigned d) {
    for (int i = 0; i < MAX_SHM; i++) {
        if (g_shm[i].shm_attached && g_shm[i].dpy == dpy && g_shm[i].w == w && g_shm[i].h == h && g_shm[i].d == d)
            return &g_shm[i];
    }
    for (int i = 0; i < MAX_SHM; i++) {
        if (!g_shm[i].shm_attached) {
            ShmCache *c = &g_shm[i];
            memset(c, 0, sizeof(*c));
            c->shminfo.shmid = -1;
            int scr = p_DefaultScreen ? p_DefaultScreen(dpy) : 0;
            void *vis = p_DefaultVisual ? p_DefaultVisual(dpy, scr) : NULL;
            c->img = p_XShmCreateImage(dpy, vis, d, 2, NULL, &c->shminfo, w, h);
            if (!c->img) return NULL;
            size_t sz = (size_t)c->img->bytes_per_line * c->img->height;
            c->shminfo.shmid = shmget(IPC_PRIVATE, sz, IPC_CREAT | 0600);
            if (c->shminfo.shmid < 0) return NULL;
            c->shminfo.shmaddr = c->img->data = shmat(c->shminfo.shmid, NULL, 0);
            c->shminfo.readOnly = 0;
            shmctl(c->shminfo.shmid, IPC_RMID, NULL);
            if (c->shminfo.shmaddr == (char*)-1) return NULL;
            c->shm_attached = p_XShmAttach(dpy, &c->shminfo);
            if (p_XSync) p_XSync(dpy, 0);
            if (!c->shm_attached) return NULL;
            c->dpy = dpy; c->w = w; c->h = h; c->d = d;
            return c;
        }
    }
    return NULL;
}

const char *glXQueryExtensionsString(void *dpy, int screen) {
    if (!real_qes) { init_orig(); real_qes = orig_dlsym(RTLD_NEXT, "glXQueryExtensionsString"); }
    const char *orig = real_qes ? real_qes(dpy, screen) : "";
    if (!is_main) return orig;
    if (strstr(orig, "GLX_EXT_texture_from_pixmap")) return orig;
    static char patched[8192];
    snprintf(patched, sizeof(patched), "%s GLX_EXT_texture_from_pixmap", orig);
    return patched;
}

unsigned long my_glXCreatePixmap(void *dpy, void *cfg, unsigned long pm, const int *attr) {
    (void)cfg; (void)attr;
    init_xshm_and_gl();
    if (!pm || !p_XGetGeometry) return 0;
    unsigned long r=0; int x=0,y=0; unsigned w=0,h=0,bw=0,dep=0;
    void *prev = p_XSetErrorHandler ? p_XSetErrorHandler(ignore_xerr) : NULL;
    int ok = p_XGetGeometry(dpy, pm, &r, &x, &y, &w, &h, &bw, &dep);
    if (p_XSync) p_XSync(dpy, 0);
    if (p_XSetErrorHandler) p_XSetErrorHandler(prev);
    if (!ok || w == 0 || h == 0) return 0;
    pthread_mutex_lock(&g_lock);
    int idx = -1;
    for (int i = 0; i < MAX_PM; i++) if (!g_pms[i].in_use) { idx = i; break; }
    if (idx < 0) { pthread_mutex_unlock(&g_lock); return 0; }
    FakeGlxPm *s = &g_pms[idx];
    s->in_use = 1;
    s->gp = g_next_gp++;
    s->pm = pm; s->w = w; s->h = h; s->d = dep; s->dpy = dpy;
    s->damage = 0; s->uploaded = 0; s->last_tex = 0;
    if (damage_init(dpy)) {
        void *prevh = guard_begin();
        XID_ dmg = p_XDamageCreate(g_ddpy, pm, 3 /* XDamageReportNonEmpty */);
        if (guard_end(prevh) || !dmg) dmg = 0;
        s->damage = dmg;
    }
    unsigned long gp = s->gp;
    pthread_mutex_unlock(&g_lock);
    return gp;
}

/* Lifecycle fix (60plus, steam-for-linux#13372): Steam also frees pixmaps
 * through glXDestroyGLXPixmap. Free only our own fake handles and forward
 * every other handle to the real implementation. */
static void (*real_destroy_modern)(void *, unsigned long);
static void (*real_destroy_legacy)(void *, unsigned long);

static int free_fake(void *dpy, unsigned long gp) {
    int found = 0;
    pthread_mutex_lock(&g_lock);
    for (int i = 0; i < MAX_PM; i++) {
        if (g_pms[i].in_use && g_pms[i].gp == gp && g_pms[i].dpy == dpy) {
            g_pms[i].in_use = 0;
            if (g_pms[i].damage && g_ddpy) {
                /* The server may already have freed it with the pixmap: ignore errors. */
                void *prevh = guard_begin();
                p_XDamageDestroy(g_ddpy, g_pms[i].damage);
                guard_end(prevh);
                g_pms[i].damage = 0;
            }
            found = 1;
            break;
        }
    }
    pthread_mutex_unlock(&g_lock);
    return found;
}

void my_glXDestroyPixmap(void *dpy, unsigned long gp) {
    if (free_fake(dpy, gp)) return;
    if (!real_destroy_modern) { init_orig(); real_destroy_modern = orig_dlsym(RTLD_NEXT, "glXDestroyPixmap"); }
    if (real_destroy_modern) real_destroy_modern(dpy, gp);
}

void my_glXDestroyGLXPixmap(void *dpy, unsigned long gp) {
    if (free_fake(dpy, gp)) return;
    if (!real_destroy_legacy) { init_orig(); real_destroy_legacy = orig_dlsym(RTLD_NEXT, "glXDestroyGLXPixmap"); }
    if (real_destroy_legacy) real_destroy_legacy(dpy, gp);
}

void my_glXReleaseTexImageEXT(void *dpy, unsigned long gp, int buf) {
    (void)dpy; (void)gp; (void)buf;
}

void my_glXQueryDrawable(void *dpy, unsigned long draw, int attr, unsigned int *val) {
    pthread_mutex_lock(&g_lock);
    FakeGlxPm *s = NULL;
    for (int i = 0; i < MAX_PM; i++) if (g_pms[i].in_use && g_pms[i].gp == draw) { s = &g_pms[i]; break; }
    unsigned w = s ? s->w : 0, h = s ? s->h : 0;
    pthread_mutex_unlock(&g_lock);
    if (s) {
        if (val) {
            if (attr == 0x20D4) *val = 0;
            else if (attr == 0x801D) *val = w;
            else if (attr == 0x801E) *val = h;
            else if (attr == 0x20D5) *val = 0x20DA;
            else if (attr == 0x20D6) *val = 0x20DC;
            else *val = 0;
        }
        return;
    }
    if (!real_qd) { init_orig(); real_qd = orig_dlsym(RTLD_NEXT, "glXQueryDrawable"); }
    if (real_qd) real_qd(dpy, draw, attr, val);
}

void my_glXBindTexImageEXT(void *dpy, unsigned long gp, int buf, const int *attr) {
    (void)buf; (void)attr;
    init_xshm_and_gl();
    if (!p_XShmCreateImage || !p_XShmGetImage || !p_glTexImage2D || !p_glTexSubImage2D) return;
    pthread_mutex_lock(&g_lock);
    FakeGlxPm *s = NULL;
    for (int i = 0; i < MAX_PM; i++) if (g_pms[i].in_use && g_pms[i].gp == gp) { s = &g_pms[i]; break; }
    if (!s || !s->pm || !s->w || !s->h) { pthread_mutex_unlock(&g_lock); return; }
    unsigned long pm = s->pm;
    unsigned w = s->w, h = s->h, d = s->d;
    st_bind++;

    int cur_w = 0, cur_h = 0, tex = 0;
    if (p_glGetTexLevelParameteriv) {
        p_glGetTexLevelParameteriv(0x0DE1, 0, 0x1000, &cur_w);
        p_glGetTexLevelParameteriv(0x0DE1, 0, 0x1001, &cur_h);
    }
    if (p_glGetIntegerv) p_glGetIntegerv(0x8069 /* GL_TEXTURE_BINDING_2D */, &tex);
    int size_ok = ((unsigned)cur_w == w && (unsigned)cur_h == h);
    int slot = (tex >= 0 ? tex : -tex) % TEX_SLOTS;
    int tex_ok = tex != 0 && s->uploaded && s->last_tex == tex &&
                 g_tex_owner[slot].tex == tex && g_tex_owner[slot].gp == gp;

    /* Collect what changed since the last bind (also clears the damage). */
    XRect_ *rects = NULL; int nr = 0, dmg_err = 1;
    if (s->damage && g_ddpy) {
        damage_drain();
        void *prevh = guard_begin();
        p_XDamageSubtract(g_ddpy, s->damage, 0, g_region);
        rects = p_XFixesFetchRegion(g_ddpy, g_region, &nr);
        dmg_err = guard_end(prevh);
    }

    int full = !(size_ok && tex_ok && !dmg_err);
    int bx0 = 0, by0 = 0, bx1 = 0, by1 = 0;   /* clipped bounding box of damage */
    if (!full) {
        if (nr <= 0 || !rects) {               /* nothing changed: reuse texture */
            st_skip++;
            if (rects) p_XFree(rects);
            stats_tick();
            pthread_mutex_unlock(&g_lock);
            return;
        }
        bx0 = w; by0 = h;
        for (int i = 0; i < nr; i++) {
            int x0 = rects[i].x, y0 = rects[i].y;
            int x1 = x0 + rects[i].width, y1 = y0 + rects[i].height;
            if (x0 < 0) x0 = 0;
            if (y0 < 0) y0 = 0;
            if (x1 > (int)w) x1 = w;
            if (y1 > (int)h) y1 = h;
            if (x1 <= x0 || y1 <= y0) continue;
            if (x0 < bx0) bx0 = x0;
            if (y0 < by0) by0 = y0;
            if (x1 > bx1) bx1 = x1;
            if (y1 > by1) by1 = y1;
        }
        if (bx1 <= bx0 || by1 <= by0) {         /* damage was outside the pixmap */
            st_skip++;
            p_XFree(rects);
            stats_tick();
            pthread_mutex_unlock(&g_lock);
            return;
        }
        /* Large changes: one full copy is cheaper than many small ones. */
        if ((unsigned long long)(bx1 - bx0) * (by1 - by0) * 10 > (unsigned long long)w * h * 6)
            full = 1;
    }

    ShmCache *c = get_shm_for(dpy, w, h, d);
    if (c && !full && c->img->bits_per_pixel != 32) full = 1;
    if (c && full) {
        void *prev = p_XSetErrorHandler ? p_XSetErrorHandler(ignore_xerr) : NULL;
        int ok = p_XShmGetImage(dpy, pm, c->img, 0, 0, 0xFFFFFFFFUL);
        if (p_XSetErrorHandler) p_XSetErrorHandler(prev);
        if (ok) {
            if (p_glPixelStorei) p_glPixelStorei(0x0CF2, 0);
            if (size_ok) {
                p_glTexSubImage2D(0x0DE1, 0, 0, 0, w, h, 0x80E1, 0x1401, c->img->data);
            } else {
                p_glTexImage2D(0x0DE1, 0, 0x8058, w, h, 0, 0x80E1, 0x1401, c->img->data);
            }
            s->uploaded = 1; s->last_tex = tex;
            g_tex_owner[slot].tex = tex; g_tex_owner[slot].gp = gp;
            st_full++; st_bytes += (unsigned long long)c->img->bytes_per_line * h;
        } else {
            s->uploaded = 0;
        }
    } else if (c) {
        /* Copy only the damaged bounding box: shrink the shm image header
         * temporarily so the server writes a tightly packed sub-rectangle. */
        int rw = bx1 - bx0, rh = by1 - by0;
        int ow = c->img->width, oh = c->img->height, obpl = c->img->bytes_per_line;
        c->img->width = rw; c->img->height = rh; c->img->bytes_per_line = rw * 4;
        void *prev = p_XSetErrorHandler ? p_XSetErrorHandler(ignore_xerr) : NULL;
        int ok = p_XShmGetImage(dpy, pm, c->img, bx0, by0, 0xFFFFFFFFUL);
        if (p_XSetErrorHandler) p_XSetErrorHandler(prev);
        c->img->width = ow; c->img->height = oh; c->img->bytes_per_line = obpl;
        if (ok) {
            if (p_glPixelStorei) p_glPixelStorei(0x0CF2, 0);
            p_glTexSubImage2D(0x0DE1, 0, bx0, by0, rw, rh, 0x80E1, 0x1401, c->img->data);
            st_part++; st_bytes += (unsigned long long)rw * rh * 4;
        } else {
            s->uploaded = 0;   /* force a full copy next time */
        }
    }
    if (rects) p_XFree(rects);
    stats_tick();
    pthread_mutex_unlock(&g_lock);
}

static void *hook_sym(const char *name, void *orig_ptr) {
    if (!is_main || !name) return orig_ptr;
    if (strcmp(name, "glXCreatePixmap") == 0) return my_glXCreatePixmap;
    if (strcmp(name, "glXDestroyPixmap") == 0) { if (orig_ptr) real_destroy_modern = orig_ptr; return my_glXDestroyPixmap; }
    if (strcmp(name, "glXDestroyGLXPixmap") == 0) { if (orig_ptr) real_destroy_legacy = orig_ptr; return my_glXDestroyGLXPixmap; }
    if (strcmp(name, "glXBindTexImageEXT") == 0) return my_glXBindTexImageEXT;
    if (strcmp(name, "glXReleaseTexImageEXT") == 0) return my_glXReleaseTexImageEXT;
    if (strcmp(name, "glXQueryExtensionsString") == 0) { if (orig_ptr) real_qes = orig_ptr; return glXQueryExtensionsString; }
    if (strcmp(name, "glXQueryDrawable") == 0) { if (orig_ptr) real_qd = orig_ptr; return my_glXQueryDrawable; }
    return orig_ptr;
}

void *glXGetProcAddressARB(const unsigned char *name) {
    if (!real_gpa_arb) { init_orig(); real_gpa_arb = orig_dlsym(RTLD_NEXT, "glXGetProcAddressARB"); }
    void *p = real_gpa_arb ? real_gpa_arb(name) : NULL;
    return hook_sym((const char*)name, p);
}

void *glXGetProcAddress(const unsigned char *name) {
    if (!real_gpa) { init_orig(); real_gpa = orig_dlsym(RTLD_NEXT, "glXGetProcAddress"); }
    void *p = real_gpa ? real_gpa(name) : NULL;
    return hook_sym((const char*)name, p);
}

void *dlsym(void *handle, const char *symbol) {
    init_orig();
    void *p = orig_dlsym(handle, symbol);
    if (is_main && symbol && p) {
        if (strcmp(symbol, "glXGetProcAddressARB") == 0) { real_gpa_arb = p; return glXGetProcAddressARB; }
        if (strcmp(symbol, "glXGetProcAddress") == 0) { real_gpa = p; return glXGetProcAddress; }
        return hook_sym(symbol, p);
    }
    return p;
}
