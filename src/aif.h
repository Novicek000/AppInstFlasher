#pragma once
#include <stdint.h>
#include <stddef.h>
typedef struct { char *name; int index; uint64_t size; int on; } App;
typedef struct { App *v; int n; } Apps;

/* apk.c */
int apps_load(const char *zip, Apps *a);
int cmd_extract(const char *zip, int index, const char *dest);
int cmd_pkg(const char *apk);
int cmd_libs(const char *apk, const char *abis, const char *dest);

/* display.c */
typedef struct {
    int w, h;            /* logical size after rotation */
    uint32_t *px;        /* 0xRRGGBB canvas */
} Canvas;
int  display_open(Canvas *c, int rotation, int colors); /* colors: 0 auto, 1 rgb, 2 bgr */
void display_present(void);
void display_unrotate(int px, int py, int *lx, int *ly);
void display_native(int *w, int *h);

/* takeover.c */
int  recovery_takeover(int pid);
void recovery_release(void);

/* input.c */
enum { EV_NONE, EV_DOWN, EV_MOVE, EV_UP, EV_KEY_UP, EV_KEY_DOWN, EV_KEY_OK, EV_CHORD };
typedef struct { int type, x, y; } Event;
int  input_open(int grab);
int  input_next(Event *e, int timeout_ms); /* 1 event, 0 timeout */
void input_drain(void);
extern int input_has_touch;

/* ui.c */
enum { R_CANCEL = 10, R_TEXT = 11, R_USER = 0, R_SYSTEM = 1, R_FAIL = 12 };
int ui_run(Apps *a, const char *font, int rotation, int colors);
