/* Draws into whatever buffer recovery is currently showing (DRM or fbdev). */
#include "aif.h"
#include <drm/drm.h>
#include <drm/drm_fourcc.h>
#include <drm/drm_mode.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

static struct {
    int fd, drm, w, h, pitch, bpp, rot;
    int rs, gs, bs, rl, gl, bl;                            /* channel shift / length */
    uint32_t crtc, fb;
    uint8_t *mem;
    struct fb_var_screeninfo var;
    Canvas *c;
} D;

static void layout(int rs, int gs, int bs, int rl, int gl, int bl) {
    D.rs = rs; D.gs = gs; D.bs = bs; D.rl = rl; D.gl = gl; D.bl = bl;
}

static int format_layout(uint32_t f) {
    switch (f) {
    case DRM_FORMAT_XRGB8888: case DRM_FORMAT_ARGB8888: layout(16, 8, 0, 8, 8, 8); return 32;
    case DRM_FORMAT_XBGR8888: case DRM_FORMAT_ABGR8888: layout(0, 8, 16, 8, 8, 8); return 32;
    case DRM_FORMAT_RGBX8888: case DRM_FORMAT_RGBA8888: layout(24, 16, 8, 8, 8, 8); return 32;
    case DRM_FORMAT_BGRX8888: case DRM_FORMAT_BGRA8888: layout(8, 16, 24, 8, 8, 8); return 32;
    case DRM_FORMAT_RGB565: layout(11, 5, 0, 5, 6, 5); return 16;
    case DRM_FORMAT_BGR565: layout(0, 5, 11, 5, 6, 5); return 16;
    }
    return 0;
}

/* Old kernels do not report channel order. TWRP's accent colour is a strong
 * blue, so the picture already on screen tells which end of the pixel is blue. */
static void guess_order(void) {
    long lo = 0, hi = 0;
    for (int y = 0; y < D.h; y += 3) {
        const uint8_t *p = D.mem + (size_t)y * D.pitch;
        for (int x = 0; x < D.w; x += 3) {
            int a = p[x * 4], b = p[x * 4 + 2];
            if (a > b + 60) lo++; else if (b > a + 60) hi++;
        }
    }
    if (hi > lo) layout(0, 8, 16, 8, 8, 8); else layout(16, 8, 0, 8, 8, 8);
    fprintf(stderr, "colour order guessed: %ld/%ld\n", lo, hi);
}

static int find_scanout(int fd) {
    struct drm_set_client_cap cap = { DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1 };
    ioctl(fd, DRM_IOCTL_SET_CLIENT_CAP, &cap);
    uint32_t ids[128];
    long best = 0;
    struct drm_mode_card_res res = {0};
    uint32_t crtcs[32];
    res.crtc_id_ptr = (uintptr_t)crtcs; res.count_crtcs = 32;
    if (!ioctl(fd, DRM_IOCTL_MODE_GETRESOURCES, &res))
        for (uint32_t i = 0; i < res.count_crtcs && i < 32; i++) {
            struct drm_mode_crtc c = { .crtc_id = crtcs[i] };
            if (ioctl(fd, DRM_IOCTL_MODE_GETCRTC, &c) || !c.mode_valid || !c.fb_id) continue;
            long area = (long)c.mode.hdisplay * c.mode.vdisplay;
            if (area > best) { best = area; D.crtc = c.crtc_id; D.fb = c.fb_id; }
        }
    if (best) return 0;
    struct drm_mode_get_plane_res pr = { (uintptr_t)ids, 128 };
    if (ioctl(fd, DRM_IOCTL_MODE_GETPLANERESOURCES, &pr)) return -1;
    for (uint32_t i = 0; i < pr.count_planes && i < 128; i++) {
        struct drm_mode_get_plane p = { .plane_id = ids[i] };
        if (ioctl(fd, DRM_IOCTL_MODE_GETPLANE, &p) || !p.crtc_id || !p.fb_id) continue;
        struct drm_mode_fb_cmd f = { .fb_id = p.fb_id };
        if (ioctl(fd, DRM_IOCTL_MODE_GETFB, &f)) continue;
        long area = (long)f.width * f.height;
        if (area > best) { best = area; D.crtc = p.crtc_id; D.fb = p.fb_id; }
    }
    return best ? 0 : -1;
}

static int open_drm(void) {
    char path[32];
    for (int i = 0; i < 4; i++) {
        snprintf(path, sizeof path, "/dev/dri/card%d", i);
        int fd = open(path, O_RDWR | O_CLOEXEC);
        if (fd < 0) continue;
        D.crtc = D.fb = 0;
        if (find_scanout(fd)) { close(fd); continue; }
        struct drm_mode_fb_cmd f = { .fb_id = D.fb };
        if (ioctl(fd, DRM_IOCTL_MODE_GETFB, &f) || !f.handle || (f.bpp != 32 && f.bpp != 16)) { close(fd); continue; }
        struct drm_mode_map_dumb m = { .handle = f.handle };
        if (ioctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &m)) { close(fd); continue; }
        D.mem = mmap(NULL, (size_t)f.pitch * f.height, PROT_READ | PROT_WRITE, MAP_SHARED, fd, m.offset);
        if (D.mem == MAP_FAILED) { close(fd); continue; }
        D.fd = fd; D.drm = 1; D.w = f.width; D.h = f.height; D.pitch = f.pitch; D.bpp = f.bpp;
        int known = 0;
#ifdef DRM_IOCTL_MODE_GETFB2
        struct drm_mode_fb_cmd2 f2 = { .fb_id = D.fb };
        if (!ioctl(fd, DRM_IOCTL_MODE_GETFB2, &f2)) known = format_layout(f2.pixel_format);
#endif
        if (!known) { if (D.bpp == 16) format_layout(DRM_FORMAT_RGB565); else guess_order(); }
        int r = ioctl(fd, DRM_IOCTL_SET_MASTER, 0);
        fprintf(stderr, "drm %s %dx%d bpp %d master %s\n", path, D.w, D.h, D.bpp, r ? strerror(errno) : "ok");
        return 0;
    }
    return -1;
}

static int open_fbdev(void) {
    int fd = open("/dev/graphics/fb0", O_RDWR | O_CLOEXEC);
    if (fd < 0) fd = open("/dev/fb0", O_RDWR | O_CLOEXEC);
    if (fd < 0) return -1;
    struct fb_fix_screeninfo fix;
    if (ioctl(fd, FBIOGET_FSCREENINFO, &fix) || ioctl(fd, FBIOGET_VSCREENINFO, &D.var) ||
        (D.var.bits_per_pixel != 32 && D.var.bits_per_pixel != 16)) { close(fd); return -1; }
    size_t len = (size_t)fix.line_length * (D.var.yoffset + D.var.yres);
    uint8_t *m = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (m == MAP_FAILED) { close(fd); return -1; }
    D.fd = fd; D.drm = 0; D.w = D.var.xres; D.h = D.var.yres; D.pitch = fix.line_length; D.bpp = D.var.bits_per_pixel;
    D.mem = m + (size_t)D.var.yoffset * fix.line_length + D.var.xoffset * (D.bpp / 8);
    if (D.var.red.length && D.var.green.length && D.var.blue.length)
        layout(D.var.red.offset, D.var.green.offset, D.var.blue.offset, D.var.red.length, D.var.green.length, D.var.blue.length);
    else format_layout(D.bpp == 16 ? DRM_FORMAT_RGB565 : DRM_FORMAT_XRGB8888);
    fprintf(stderr, "fbdev %dx%d bpp %d\n", D.w, D.h, D.bpp);
    return 0;
}

int display_open(Canvas *c, int rotation, int colors) {
    if (open_drm() && open_fbdev()) return -1;
    if (colors && D.bpp == 32) format_layout(colors == 1 ? DRM_FORMAT_XRGB8888 : DRM_FORMAT_XBGR8888);
    D.rot = ((rotation / 90) % 4 + 4) % 4;
    D.c = c;
    c->w = D.rot & 1 ? D.h : D.w;
    c->h = D.rot & 1 ? D.w : D.h;
    c->px = malloc((size_t)c->w * c->h * 4);
    return c->px ? 0 : -1;
}

void display_native(int *w, int *h) { *w = D.w; *h = D.h; }

void display_unrotate(int x, int y, int *lx, int *ly) {
    switch (D.rot) {
    case 1: *lx = y; *ly = D.w - 1 - x; break;
    case 2: *lx = D.w - 1 - x; *ly = D.h - 1 - y; break;
    case 3: *lx = D.h - 1 - y; *ly = x; break;
    default: *lx = x; *ly = y;
    }
}

static void flush_drm(void) {
    static int method;
    if (method == 0) {
        for (int i = 0; i < 60; i++) {
            /* same buffer again: keeps recovery's plane setup, still refreshes the panel */
            struct drm_mode_crtc_page_flip f = { .crtc_id = D.crtc, .fb_id = D.fb };
            if (!ioctl(D.fd, DRM_IOCTL_MODE_PAGE_FLIP, &f)) return;
            if (errno != EBUSY) break;
            usleep(2000);
        }
        if (errno == EBUSY) return;
        fprintf(stderr, "page flip: %s\n", strerror(errno));
        method = 1;
    }
    struct drm_mode_fb_dirty_cmd d = { .fb_id = D.fb };
    if (ioctl(D.fd, DRM_IOCTL_MODE_DIRTYFB, &d) && method == 1) {
        fprintf(stderr, "dirtyfb: %s\n", strerror(errno));
        method = 2;
    }
}

void display_present(void) {
    int step, W = D.c->w;
    for (int y = 0; y < D.h; y++) {
        uint8_t *row = D.mem + (size_t)y * D.pitch;
        int lx, ly;
        display_unrotate(0, y, &lx, &ly);
        const uint32_t *s = D.c->px + (size_t)ly * W + lx;
        step = D.rot == 0 ? 1 : D.rot == 1 ? -W : D.rot == 2 ? -1 : W;
        for (int x = 0; x < D.w; x++, s += step) {
            uint32_t p = *s, r = p >> 16 & 255, g = p >> 8 & 255, b = p & 255;
            if (D.bpp == 32) {
                uint32_t used = 255u << D.rs | 255u << D.gs | 255u << D.bs;
                ((uint32_t *)row)[x] = r << D.rs | g << D.gs | b << D.bs | ~used;
            } else
                ((uint16_t *)row)[x] = r >> (8 - D.rl) << D.rs | g >> (8 - D.gl) << D.gs | b >> (8 - D.bl) << D.bs;
        }
    }
    __sync_synchronize();
    if (D.drm) flush_drm();
    else {
        D.var.activate = FB_ACTIVATE_NOW;
        ioctl(D.fd, FBIOPAN_DISPLAY, &D.var);
    }
}
