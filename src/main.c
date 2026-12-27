#include "aif.h"
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <unistd.h>

static int save(Apps *a, const char *path) {
    FILE *f = fopen(path, "w");
    if (!f) return -1;
    for (int i = 0; i < a->n; i++)
        if (a->v[i].on) fprintf(f, "%d\t%llu\t%s\n", a->v[i].index, (unsigned long long)a->v[i].size, a->v[i].name);
    return fclose(f);
}

static volatile sig_atomic_t child;
static void on_signal(int s) { (void)s; if (child > 0) kill(child, SIGKILL); }

/* The UI lives in a child: whatever happens to it, the parent wakes recovery up. */
static int cmd_menu(char **v) {
    Apps a;
    if (apps_load(v[0], &a) || !a.n) return R_FAIL;
    signal(SIGTERM, on_signal); signal(SIGINT, on_signal); signal(SIGHUP, on_signal);
    recovery_takeover(atoi(v[1]));
    pid_t p = fork();
    if (p == 0) {
        signal(SIGTERM, SIG_DFL); signal(SIGINT, SIG_DFL); signal(SIGHUP, SIG_DFL);
        int r = ui_run(&a, v[2], atoi(v[3]), atoi(v[4]));
        if (r <= R_SYSTEM && save(&a, v[5])) r = R_FAIL;
        fflush(NULL);
        _exit(r);
    }
    child = p;
    int st = 0, rc = R_FAIL;
    if (p > 0) {
        while (waitpid(p, &st, 0) < 0);
        if (WIFEXITED(st)) rc = WEXITSTATUS(st);
        else fprintf(stderr, "menu died: signal %d\n", WTERMSIG(st));
    }
    recovery_release();
    return rc;
}

static int out;
static void say(const char *s) { dprintf(out, "ui_print %s\nui_print\n", s); }

static int ask(void) {                                     /* 1 vol+, 0 vol-, -1 power or timeout */
    Event e;
    for (int i = 0; i < 120; i++) {
        if (!input_next(&e, 1000)) continue;
        i = 0;
        if (e.type == EV_KEY_UP) return 1;
        if (e.type == EV_KEY_DOWN) return 0;
        if (e.type == EV_KEY_OK) return -1;
    }
    return -1;
}

/* Fallback for screens we cannot draw on: questions in recovery's own console. */
static int cmd_text(char **v) {
    Apps a;
    char b[512];
    int r;
    out = atoi(v[1]);
    if (apps_load(v[0], &a) || !a.n || input_open(1)) return R_FAIL;
    say(" "); say("Text mode: use the volume keys."); say("Power = cancel");
    say(" "); say("Install ALL apps?"); say("  Vol+ = all    Vol- = choose one by one");
    if ((r = ask()) < 0) return R_CANCEL;
    int any = r;
    for (int i = 0; i < a.n; i++) {
        if (r) { a.v[i].on = 1; continue; }
        snprintf(b, sizeof b, "[%d/%d] %s", i + 1, a.n, a.v[i].name);
        say(b); say("  Vol+ = install    Vol- = skip");
        int q = ask();
        if (q < 0) return R_CANCEL;
        any |= a.v[i].on = q;
        say(q ? "  -> install" : "  -> skip");
    }
    if (!any) return R_CANCEL;
    say(" "); say("Install as?"); say("  Vol+ = User    Vol- = System");
    if ((r = ask()) < 0) return R_CANCEL;
    input_drain();
    return save(&a, v[2]) ? R_FAIL : r ? R_USER : R_SYSTEM;
}

int main(int c, char **v) {
    const char *m = c > 1 ? v[1] : "";
    if (!strcmp(m, "probe")) return 0;
    if (!strcmp(m, "count") && c == 3) { Apps a; if (apps_load(v[2], &a)) return 1; printf("%d\n", a.n); return 0; }
    if (!strcmp(m, "menu") && c == 8) return cmd_menu(v + 2);
    if (!strcmp(m, "text") && c == 5) return cmd_text(v + 2);
    if (!strcmp(m, "extract") && c == 5) return cmd_extract(v[2], atoi(v[3]), v[4]);
    if (!strcmp(m, "pkg") && c == 3) return cmd_pkg(v[2]);
    if (!strcmp(m, "libs") && c == 5) return cmd_libs(v[2], v[3], v[4]);
    if (!strcmp(m, "free") && c == 3) {                    /* KiB */
        struct statvfs s;
        if (statvfs(v[2], &s)) return 1;
        printf("%llu\n", (unsigned long long)s.f_bavail * s.f_frsize / 1024);
        return 0;
    }
    if (!strcmp(m, "bits") && c == 3) {                    /* 32 or 64, from an ELF header */
        unsigned char h[5];
        int f = open(v[2], O_RDONLY);
        if (f < 0 || read(f, h, 5) != 5) return 1;
        printf("%d\n", h[4] == 2 ? 64 : 32);
        return 0;
    }
    if (!strcmp(m, "verity") && c == 3) {                  /* 0 = AVB verification active */
        unsigned char h[124];
        int f = open(v[2], O_RDONLY);
        if (f < 0 || read(f, h, 124) != 124 || memcmp(h, "AVB0", 4)) return 1;
        return h[123] & 3 ? 1 : 0;
    }
    fprintf(stderr, "AppInstFlasher helper: bad arguments\n");
    return 64;
}
