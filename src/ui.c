/* The menu, in the look of the classic TWRP theme. */
#include "aif.h"
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#include "third_party/stb_truetype.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define C_BG     0x111111
#define C_BAR    0x0B78B0
#define C_BARSUB 0xD6E9F2
#define C_ACCENT 0x33B5E5
#define C_ONACC  0x06222E
#define C_TILE   0x2C2C2C
#define C_LINE   0x333333
#define C_TEXT   0xFFFFFF
#define C_MUTED  0xA9BAC3
#define C_PRESS  0x1C2A31

static Canvas C;
static stbtt_fontinfo font;
static float U;                                            /* one layout unit in pixels */
static int clip0, clip1;
static Apps *A;
static int bar_h, all_h, row_h, foot_h, list_y, list_h, scroll, focus = -2, pressed = -9;
static const char *note = "";

static int u(float v) { return (int)(v * U + .5f); }

static void rect(int x, int y, int w, int h, uint32_t c) {
    int x1 = x + w, y1 = y + h;
    if (x < 0) x = 0;
    if (y < clip0) y = clip0;
    if (x1 > C.w) x1 = C.w;
    if (y1 > clip1) y1 = clip1;
    for (; y < y1; y++) for (int i = x; i < x1; i++) C.px[(size_t)y * C.w + i] = c;
}

static void blend(int x, int y, uint32_t c, int a) {
    if (x < 0 || x >= C.w || y < clip0 || y >= clip1 || a <= 0) return;
    if (a > 255) a = 255;
    uint32_t *p = &C.px[(size_t)y * C.w + x], o = *p;
    int r = ((c >> 16 & 255) * a + (o >> 16 & 255) * (255 - a)) / 255;
    int g = ((c >> 8 & 255) * a + (o >> 8 & 255) * (255 - a)) / 255;
    int b = ((c & 255) * a + (o & 255) * (255 - a)) / 255;
    *p = r << 16 | g << 8 | b;
}

static void line(float x0, float y0, float x1, float y1, float w, uint32_t c) {
    float dx = x1 - x0, dy = y1 - y0, l2 = dx * dx + dy * dy;
    int ax = (x0 < x1 ? x0 : x1) - w - 1, bx = (x0 > x1 ? x0 : x1) + w + 1;
    int ay = (y0 < y1 ? y0 : y1) - w - 1, by = (y0 > y1 ? y0 : y1) + w + 1;
    for (int y = ay; y <= by; y++) for (int x = ax; x <= bx; x++) {
        float t = ((x - x0) * dx + (y - y0) * dy) / l2;
        t = t < 0 ? 0 : t > 1 ? 1 : t;
        float ex = x - x0 - t * dx, ey = y - y0 - t * dy;
        blend(x, y, c, (int)((w / 2 + .5f - __builtin_sqrtf(ex * ex + ey * ey)) * 255));
    }
}

/* glyph cache: labels repeat on every frame while scrolling */
typedef struct { int cp, size, w, h, ox, oy; unsigned char *bm; } Glyph;
static Glyph cache[1024];

static Glyph *glyph(int cp, int size) {
    unsigned h = (cp * 31u + size * 131u) & 1023;
    Glyph *g = &cache[h];
    if (!g->size || g->cp != cp || g->size != size) {
        if (g->bm) stbtt_FreeBitmap(g->bm, 0);
        float s = stbtt_ScaleForPixelHeight(&font, size);
        g->bm = stbtt_GetCodepointBitmap(&font, s, s, cp, &g->w, &g->h, &g->ox, &g->oy);
        g->cp = cp; g->size = size;
    }
    return g;
}

static int next_cp(const char **s) {
    const unsigned char *p = (const unsigned char *)*s;
    int c = *p++, n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    if (n) c &= 0x3F >> n;
    while (n-- && (*p & 0xC0) == 0x80) c = c << 6 | (*p++ & 0x3F);
    *s = (const char *)p;
    return c;
}

static float advance(int cp, int size) {
    int a, l;
    stbtt_GetCodepointHMetrics(&font, cp, &a, &l);
    return a * stbtt_ScaleForPixelHeight(&font, size);
}

static float width(const char *s, int size) {
    float w = 0;
    while (*s) w += advance(next_cp(&s), size);
    return w;
}

/* Draws text vertically centred on cy; adds an ellipsis when wider than max. */
static void text(float x, int cy, const char *s, int size, uint32_t c, float max, int bold) {
    int asc, desc, gap;
    stbtt_GetFontVMetrics(&font, &asc, &desc, &gap);
    float sc = stbtt_ScaleForPixelHeight(&font, size), end = x + max;
    int base = cy + (int)((asc + desc) * sc / 2), cut = max > 0 && width(s, size) > max;
    if (cut) end -= width("...", size);
    for (int dots = 0; *s;) {
        int cp = next_cp(&s);
        float a = advance(cp, size);
        if (cut && !dots && x + a > end) { s = "..."; dots = 1; continue; }
        Glyph *g = glyph(cp, size);
        if (g->bm) for (int k = 0; k <= bold; k++)
            for (int j = 0; j < g->h; j++) for (int i = 0; i < g->w; i++)
                blend((int)x + g->ox + i + k, base + g->oy + j, c, g->bm[j * g->w + i]);
        x += a;
    }
}

static void ctext(int x, int w, int cy, const char *s, int size, uint32_t c, int bold) {
    float tw = width(s, size);
    text(x + (w - tw) / 2, cy, s, size, c, 0, bold);
}

static int count(void) { int k = 0; for (int i = 0; i < A->n; i++) k += A->v[i].on; return k; }

static void frame(int x, int y, int w, int h, int t, uint32_t c) {
    rect(x, y, w, t, c); rect(x, y + h - t, w, t, c); rect(x, y, t, h, c); rect(x + w - t, y, t, h, c);
}

static void check(int x, int cy, int on) {
    int s = u(16), y = cy - s / 2;
    if (on) {
        rect(x, y, s, s, C_ACCENT);
        line(x + s * .22f, y + s * .52f, x + s * .42f, y + s * .72f, u(2), C_ONACC);
        line(x + s * .42f, y + s * .72f, x + s * .79f, y + s * .29f, u(2), C_ONACC);
    } else frame(x, y, s, s, u(1.6f), C_MUTED);
}

static int max_scroll(void) { int m = A->n * row_h - list_h; return m > 0 ? m : 0; }

static void draw(void) {
    char b[96];
    int k = count(), cy;
    clip0 = 0; clip1 = C.h;
    rect(0, 0, C.w, C.h, C_BG);

    clip0 = list_y; clip1 = list_y + list_h;
    for (int i = scroll / row_h; i < A->n && i * row_h - scroll < list_h; i++) {
        App *p = &A->v[i];
        int y = list_y + i * row_h - scroll;
        cy = y + row_h / 2;
        if (pressed == i) rect(0, y, C.w, row_h, C_PRESS);
        check(u(12), cy, p->on);
        rect(u(38), cy - u(12), u(24), u(24), C_TILE);
        const char *q = p->name;
        char ini[8] = "";
        next_cp(&q);
        memcpy(ini, p->name, q - p->name < 7 ? q - p->name : 1);
        if (ini[0] >= 'a' && ini[0] <= 'z') ini[0] -= 32;
        ctext(u(38), u(24), cy, ini, u(14), C_TEXT, 1);
        if (p->size >= 1048576) snprintf(b, sizeof b, "%.0f MB", p->size / 1048576.0);
        else snprintf(b, sizeof b, "%.0f KB", p->size / 1024.0 + .5);
        float sw = width(b, u(10));
        text(C.w - u(12) - sw, cy, b, u(10), C_MUTED, 0, 0);
        text(u(70), cy, p->name, u(13), C_TEXT, C.w - u(70) - u(20) - sw, 0);
        rect(u(12), y + row_h - 1, C.w - u(24), U > 3 ? 2 : 1, C_LINE);
        if (focus == i) frame(u(3), y + u(2), C.w - u(6), row_h - u(4), u(1.6f), C_ACCENT);
    }
    if (max_scroll()) {
        int h = (long)list_h * list_h / (A->n * row_h);
        if (h < u(20)) h = u(20);
        rect(C.w - u(3), list_y + (long)(list_h - h) * scroll / max_scroll(), u(2), h, C_ACCENT);
    }
    clip0 = 0; clip1 = C.h;

    rect(0, 0, C.w, bar_h, C_BAR);
    cy = bar_h - u(24);
    text(u(12), cy - u(8), "AppInstFlasher", u(18), C_TEXT, 0, 1);
    snprintf(b, sizeof b, "%d of %d selected", k, A->n);
    text(u(12), cy + u(10), b, u(12), C_BARSUB, 0, 0);
    int xc = C.w - u(22), s = u(6);
    if (pressed == -3) rect(C.w - u(44), bar_h - u(46), u(44), u(44), 0x096490);
    line(xc - s, cy - s, xc + s, cy + s, u(1.8f), C_TEXT);
    line(xc - s, cy + s, xc + s, cy - s, u(1.8f), C_TEXT);

    if (pressed == -1) rect(0, bar_h, C.w, all_h, C_PRESS);
    check(u(12), bar_h + all_h / 2, A->n && k == A->n);
    text(u(38), bar_h + all_h / 2, k == A->n ? "Deselect all" : "Select all", u(13), C_ACCENT, 0, 0);
    rect(0, bar_h + all_h - u(1), C.w, u(1), C_BAR);
    if (focus == -1) frame(u(3), bar_h + u(2), C.w - u(6), all_h - u(5), u(1.6f), C_ACCENT);

    int fy = C.h - foot_h, bw = (C.w - u(24)) / 2, by = fy + u(20), bh = u(40);
    rect(0, fy, C.w, foot_h, C_BG);
    rect(0, fy, C.w, U > 3 ? 2 : 1, C_LINE);
    ctext(0, C.w, fy + u(11), note, u(11), C_ACCENT, 0);
    rect(u(8), by, bw, bh, pressed == -4 ? 0x2796BF : C_ACCENT);
    rect(u(16) + bw, by, bw, bh, pressed == -5 ? 0x444444 : C_TILE);
    ctext(u(8), bw, by + bh / 2, "Install as User", u(13), C_ONACC, 1);
    ctext(u(16) + bw, bw, by + bh / 2, "Install as System", u(13), C_TEXT, 1);
    if (focus == A->n) frame(u(8), by, bw, bh, u(2), C_TEXT);
    if (focus == A->n + 1) frame(u(16) + bw, by, bw, bh, u(2), C_TEXT);
    display_present();
}

/* -1 select all, 0.. row, -3 close, -4 user, -5 system, -9 nothing */
static int hit(int x, int y) {
    if (y < bar_h) return x > C.w - u(48) ? -3 : -9;
    if (y < bar_h + all_h) return -1;
    if (y < list_y + list_h) { int i = (y - list_y + scroll) / row_h; return i < A->n ? i : -9; }
    if (y < C.h - foot_h + u(16)) return -9;
    return x < C.w / 2 ? -4 : -5;
}

static int activate(int t) {                               /* result code, or -1 to keep going */
    note = "";
    if (t >= 0 && t < A->n) A->v[t].on ^= 1;
    else if (t == -1) { int v = count() < A->n; for (int i = 0; i < A->n; i++) A->v[i].on = v; }
    else if (t == -3) return R_CANCEL;
    else if (t == -4 || t == -5) {
        if (count()) return t == -4 ? R_USER : R_SYSTEM;
        note = "Select at least one app first";
    }
    return -1;
}

static void clamp(void) {
    if (scroll > max_scroll()) scroll = max_scroll();
    if (scroll < 0) scroll = 0;
}

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }

int ui_run(Apps *a, const char *path, int rotation, int colors) {
    A = a;
    FILE *f = fopen(path, "rb");
    if (!f) return R_FAIL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    rewind(f);
    unsigned char *d = malloc(n);
    if (!d || fread(d, 1, n, f) != (size_t)n || !stbtt_InitFont(&font, d, 0)) return R_FAIL;
    fclose(f);
    if (display_open(&C, rotation, colors)) return R_FAIL;
    if (input_open(1)) return R_FAIL;

    U = (C.w < C.h * .62f ? C.w : C.h * .62f) / 240.f;
    if (U < 1) U = 1;
    int tall = C.h > C.w * 1.95f;                          /* room for a notch and round corners */
    bar_h = u(tall ? 68 : 48); all_h = u(38); row_h = u(40); foot_h = u(tall ? 76 : 68);
    list_y = bar_h + all_h;
    list_h = C.h - foot_h - list_y;
    if (!input_has_touch) { focus = -1; note = "Volume: move   Power: select"; }

    int down = 0, sx = 0, sy = 0, last = 0, drag = 0, rc = -1;
    float vel = 0;
    double lt = 0;
    draw();
    while (rc < 0) {
        Event e;
        int moving = !down && (vel > 40 || vel < -40);
        if (!input_next(&e, moving ? 12 : 5000)) {
            if (moving) {
                double t = now(); float dt = t - lt; lt = t;
                int old = scroll;
                scroll += (int)(vel * dt); clamp();
                vel *= 1 - (dt * 3.5f > .9f ? .9f : dt * 3.5f);
                if (old == scroll) vel = 0;
            }
            draw();                                        /* also repaints if something drew over us */
            continue;
        }
        /* merge queued moves so slow panels keep up */
        for (Event m; e.type == EV_MOVE && input_next(&m, 0);) { e = m; }
        switch (e.type) {
        case EV_DOWN:
            down = 1; drag = moving; vel = 0; sx = e.x; sy = last = e.y; lt = now();
            focus = -2; pressed = drag ? -9 : hit(sx, sy);
            break;
        case EV_MOVE:
            if (!drag && (abs(e.y - sy) > u(8) || abs(e.x - sx) > u(14))) { drag = 1; pressed = -9; last = e.y; }
            if (drag && sy >= list_y && sy < list_y + list_h) {
                double t = now(); float dt = t - lt;
                if (dt > .001f) { vel = vel * .4f + (last - e.y) / dt * .6f; lt = t; }
                scroll += last - e.y; last = e.y; clamp();
            }
            break;
        case EV_UP:
            if (down && !drag && pressed != -9) rc = activate(pressed);
            if (!drag || now() - lt > .08) vel = 0;
            lt = now(); down = 0; pressed = -9;
            break;
        case EV_KEY_UP: case EV_KEY_DOWN:
            if (focus < -1) focus = -1;
            else focus += e.type == EV_KEY_DOWN ? 1 : -1;
            if (focus < -1) focus = A->n + 1;
            if (focus > A->n + 1) focus = -1;
            if (focus >= 0 && focus < A->n) {
                if (focus * row_h < scroll) scroll = focus * row_h;
                if ((focus + 1) * row_h > scroll + list_h) scroll = (focus + 1) * row_h - list_h;
            }
            note = "Volume: move   Power: select";
            break;
        case EV_KEY_OK:
            if (focus == -2) focus = -1;
            else rc = activate(focus == A->n ? -4 : focus == A->n + 1 ? -5 : focus);
            break;
        case EV_CHORD: rc = R_TEXT; break;
        }
        if (rc < 0) draw();
    }
    note = rc == R_CANCEL ? "Cancelled" : rc == R_TEXT ? "Switching to text mode" : "Installing...";
    draw();
    input_drain();
    return rc;
}
