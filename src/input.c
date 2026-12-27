/* evdev: multitouch protocols A and B, plain touch, and the hardware keys. */
#include "aif.h"
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#define BIT(a, b) ((a)[(b) / 8] >> ((b) % 8) & 1)
/* The kernel ABI layout; libc's own struct is wrong on 32-bit with 64-bit time. */
struct kev { unsigned long sec, usec; uint16_t type, code; int32_t value; };
typedef struct { int mt, slot, x0, x1, y0, y1, x, y, down, was, seen, sx, sy; } Dev;
static struct pollfd P[32];
static Dev V[32];
static int n, vol_up, vol_dn, chord;
int input_has_touch;

int input_open(int grab) {
    for (int i = 0; i < 32; i++) {
        char p[32];
        snprintf(p, sizeof p, "/dev/input/event%d", i);
        int fd = open(p, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;
        uint8_t ab[ABS_CNT / 8 + 1] = {0}, kb[KEY_CNT / 8 + 1] = {0}, pr[INPUT_PROP_CNT / 8 + 1] = {0};
        ioctl(fd, EVIOCGBIT(EV_ABS, sizeof ab), ab);
        ioctl(fd, EVIOCGBIT(EV_KEY, sizeof kb), kb);
        ioctl(fd, EVIOCGPROP(sizeof pr), pr);
        Dev d = {0};
        int mt = BIT(ab, ABS_MT_POSITION_X) && BIT(ab, ABS_MT_POSITION_Y);
        int st = BIT(ab, ABS_X) && BIT(ab, ABS_Y) && (BIT(kb, BTN_TOUCH) || BIT(kb, BTN_LEFT));
        int touch = (mt || st) && !BIT(pr, INPUT_PROP_POINTER);
        if (!touch && !BIT(kb, KEY_VOLUMEUP) && !BIT(kb, KEY_VOLUMEDOWN) && !BIT(kb, KEY_POWER)) { close(fd); continue; }
        if (touch) {
            struct input_absinfo a;
            d.mt = mt ? 1 : 2;
            if (!ioctl(fd, EVIOCGABS(mt ? ABS_MT_POSITION_X : ABS_X), &a)) { d.x0 = a.minimum; d.x1 = a.maximum; }
            if (!ioctl(fd, EVIOCGABS(mt ? ABS_MT_POSITION_Y : ABS_Y), &a)) { d.y0 = a.minimum; d.y1 = a.maximum; }
            input_has_touch = 1;
        }
        /* otherwise recovery would replay every tap once it wakes up */
        if (grab) ioctl(fd, EVIOCGRAB, 1);
        P[n].fd = fd; P[n].events = POLLIN; V[n++] = d;
    }
    return n ? 0 : -1;
}

static int key(int code, int val, Event *e) {
    if (val == 2) return 0;
    if (code == KEY_VOLUMEUP) vol_up = val;
    else if (code == KEY_VOLUMEDOWN) vol_dn = val;
    else if (code == KEY_POWER || code == KEY_ENTER) { if (val) e->type = EV_KEY_OK; return val; }
    else return 0;
    if (vol_up && vol_dn) { chord = 1; e->type = EV_CHORD; return 1; }
    if (val) return 0;                                     /* act on release, so a chord is not a step */
    if (chord) { if (!vol_up && !vol_dn) chord = 0; return 0; }
    e->type = code == KEY_VOLUMEUP ? EV_KEY_UP : EV_KEY_DOWN;
    return 1;
}

static int sync_dev(Dev *d, Event *e) {
    if (d->mt == 1 && d->seen == 0 && d->was && d->down == 2) d->down = 0;   /* protocol A lift */
    d->seen = 0;
    int nw, nh;
    display_native(&nw, &nh);
    long rx = d->x1 > d->x0 ? d->x1 - d->x0 + 1 : nw, ry = d->y1 > d->y0 ? d->y1 - d->y0 + 1 : nh;
    int px = (long long)(d->x - d->x0) * nw / rx, py = (long long)(d->y - d->y0) * nh / ry;
    int down = d->down != 0;
    if (!down && !d->was) return 0;
    e->type = down ? (d->was ? EV_MOVE : EV_DOWN) : EV_UP;
    display_unrotate(px, py, &e->x, &e->y);
    d->was = down;
    return 1;
}

static int feed(Dev *d, struct kev *v, Event *e) {
    if (v->type == EV_KEY) {
        if (d->mt && (v->code == BTN_TOUCH || v->code == BTN_LEFT)) {
            if (d->mt == 2) d->down = v->value != 0;
            else if (!v->value) d->down = 0;
            return 0;
        }
        return key(v->code, v->value, e);
    }
    if (v->type == EV_ABS && d->mt == 2) {
        if (v->code == ABS_X) d->x = v->value;
        if (v->code == ABS_Y) d->y = v->value;
    } else if (v->type == EV_ABS && d->mt == 1) {
        if (v->code == ABS_MT_SLOT) d->slot = v->value;
        if (d->slot) return 0;                             /* first finger only */
        if (v->code == ABS_MT_TRACKING_ID) d->down = v->value >= 0 ? 1 : 0;
        if (v->code == ABS_MT_POSITION_X || v->code == ABS_MT_POSITION_Y) {
            if (d->seen >= 2) return 0;                    /* protocol A: ignore finger two */
            if (v->code == ABS_MT_POSITION_X) d->x = v->value; else d->y = v->value;
            d->seen++;
            if (!d->down) d->down = 2;
        }
    } else if (v->type == EV_SYN && v->code == SYN_REPORT && d->mt)
        return sync_dev(d, e);
    return 0;
}

int input_next(Event *e, int timeout) {
    e->type = EV_NONE;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < n; i++) {
            struct kev v;
            while (read(P[i].fd, &v, sizeof v) == sizeof v)
                if (feed(&V[i], &v, e)) return 1;
        }
        if (pass || poll(P, n, timeout) <= 0) return 0;
    }
    return 0;
}

void input_drain(void) {                                   /* let the finger and keys go up first */
    Event e;
    for (int i = 0; i < 40; i++) {
        int busy = vol_up || vol_dn;
        for (int k = 0; k < n; k++) busy |= V[k].was;
        if (!busy) break;
        input_next(&e, 50);
    }
    usleep(120000);
    while (input_next(&e, 0));
}
