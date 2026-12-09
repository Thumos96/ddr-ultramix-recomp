/*
 * step_log.c -- what the player stepped and how each step was judged, per
 * song, for bug reports; and the same steps played back.
 *
 * recompose's own RECOMP_INPUT_RECORD writes controller presses timed in
 * milliseconds from the first pad read. Played back, those drift by however
 * long the loading took, which is fine for a menu path and useless for a
 * judgement a tick wide. So this logs DDR's own input, keyed by the song's
 * own clock (+0xC6D0 of the play object, 1/150 s ticks):
 *
 *   - each frame the game's input block changes (built by sub_0002D340, the
 *     wrap in recomp_manual.c calls step_log_frame after it): the arrows held
 *     and the arrows newly pressed, with the tick and the exact song time;
 *   - each note once its judgement can no longer change: its tick, arrows,
 *     the press stored for it and the grade (exact when exact_timing kept
 *     it);
 *   - each freeze arrow when it ends: OK or NG and when.
 *
 * Debug > "Save step logs" (step_logs, default on; RECOMP_STEP_LOGS=0/1 for
 * one run). One file per launch, step_logs/<date>-<time>.txt beside the
 * executable (else the per-user folder); the newest 30 are kept. A song is a
 * few tens of KB.
 *
 * RECOMP_STEP_REPLAY=<log file> plays a log back: when a chart starts whose
 * notes match one of the log's songs (a hash of every note), that player's
 * input block is set from the log instead of the pad, frame by frame at the
 * same ticks -- the press ticks and the held arrows the mask builder would
 * have made -- so the same steps are judged again, by this build and its
 * options. The replayed run is logged too, so two logs can be compared.
 *
 * The input block (obj+0xC6E4+player*0x44): +0 held, +1 pressed less than
 * 7 ticks ago, +2 held less than 41 ticks ago, +3 newly pressed this frame,
 * then per arrow the last-held tick (+4+4i) and last-pressed tick
 * (+0x24+4i). See CLAUDE.md, "Jumps and freeze arrows".
 */
#include <stdio.h>
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <windows.h>
#include <direct.h>
#define MKDIR(p) _mkdir(p)
#else
#include <sys/stat.h>
#define MKDIR(p) mkdir(p, 0755)
#endif

extern ptrdiff_t g_xbox_mem_offset;
#define XB32(va) (*(volatile uint32_t *)((uintptr_t)(uint32_t)(va) + g_xbox_mem_offset))
#define XB8(va)  (*(volatile uint8_t *)((uintptr_t)(uint32_t)(va) + g_xbox_mem_offset))

extern const char *recomp_config_lookup(const char *env_name, const char *key);
extern void recomp_menu_add_title_debug_option(const char *key, const char *label,
                                               const char *help, volatile int *value);
extern int host_exe_path(char *out, size_t bytes);

/* recomp_manual.c */
int32_t ddr_grade_of(uint32_t press, uint32_t note);
void ddr_options(int *instant, int *exact, int *smooth);

#define PLAYERS   4
#define MAX_NOTES 0x1870                     /* the game's per-player note slots */
#define KEEP_LOGS 30

volatile int g_step_logs = 1;

static FILE *s_log;
static int s_log_failed;
static char s_dir[1024];
static unsigned s_songs;

typedef struct {
    int      active;
    uint32_t obj, chart, fp;
    int32_t  count, last_now, cursor;
    uint8_t  held;
    uint8_t  done[MAX_NOTES];                /* 1 judged, 2 freeze ended too */
    int      grades[6];                      /* none, miss, boo, good, great, perfect */
    int      ok, ng;
    int      replay;                         /* index into s_rp + 1, or 0 */
    int      rp_next;                        /* next event */
    uint8_t  rp_held;
} Player;
static Player s_pl[PLAYERS];

/* ---- the file ---- */

static void log_dir(void)
{
    char exe[1024];

    if (s_dir[0])
        return;
    if (host_exe_path(exe, sizeof exe)) {
        char *slash = strrchr(exe, '\\'), *fwd = strrchr(exe, '/');
        if (fwd > slash)
            slash = fwd;
        if (slash) {
            *slash = '\0';
#ifdef _WIN32
            snprintf(s_dir, sizeof s_dir, "%s\\step_logs", exe);
#else
            snprintf(s_dir, sizeof s_dir, "%s/step_logs", exe);
#endif
            MKDIR(s_dir);
            return;
        }
    }
    snprintf(s_dir, sizeof s_dir, "step_logs");
    MKDIR(s_dir);
}

#ifdef _WIN32
static int name_cmp(const void *a, const void *b)
{
    return strcmp((const char *)a, (const char *)b);
}

/* Keeps the newest KEEP_LOGS - 1, to make room for this one. Only names this
 * writes (YYYYMMDD-HHMMSS.txt) are touched. */
static void prune(void)
{
    static char names[512][32];
    WIN32_FIND_DATAA fd;
    char pat[1100], path[1100];
    HANDLE h;
    int n = 0, i;

    snprintf(pat, sizeof pat, "%s/????????-??????.txt", s_dir);
    h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE)
        return;
    do {
        if (n < 512 && strlen(fd.cFileName) < sizeof names[0])
            snprintf(names[n++], sizeof names[0], "%s", fd.cFileName);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    qsort(names, (size_t)n, sizeof names[0], name_cmp);
    for (i = 0; i < n - (KEEP_LOGS - 1); i++) {
        snprintf(path, sizeof path, "%s/%s", s_dir, names[i]);
        DeleteFileA(path);
    }
}
#else
static void prune(void) {}
#endif

static FILE *log_file(void)
{
    char path[1100], stamp[32];
    time_t t;
    struct tm *lt;

    if (s_log || s_log_failed)
        return s_log;
    log_dir();
    prune();
    t = time(NULL);
    lt = localtime(&t);
    strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", lt);
    snprintf(path, sizeof path, "%s%c%s.txt", s_dir, s_dir[0] && strchr(s_dir, 0x5C) ? 0x5C : 0x2F, stamp);
    s_log = fopen(path, "w");
    if (!s_log) {
        s_log_failed = 1;
        fprintf(stderr, "[STEPLOG] could not write %s\n", path);
        return NULL;
    }
    fprintf(stderr, "[STEPLOG] logging steps to %s\n", path);
    fprintf(s_log,
            "# DDR Ultramix step log, version 1. Times are the song's ticks (1/150 s).\n"
            "# song <n> p<player> chart <c> notes <count> fp <hash> instant_judge <0|1> exact_timing <0|1> smooth_scroll <0|1>\n"
            "# i <tick> <exact time> <held arrows> <new presses>       (arrow bits: 1 left, 2 down, 4 up, 8 right)\n"
            "# n <note#> <tick> <arrows> <press tick|-1> <press-note> <grade>\n"
            "# f <note#> <tick> <end tick> <OK|NG> <ended at>\n"
            "# end p<player> <tick> perfect <n> great <n> good <n> almost <n> miss <n> ok <n> ng <n>\n");
    fflush(s_log);
    return s_log;
}

/* ---- the replay ---- */

typedef struct { int32_t tick; uint8_t held, press; } Ev;
typedef struct { uint32_t fp; int used; Ev *ev; int n; } RpSong;
static RpSong *s_rp;
static int s_rp_n;

static void replay_load(void)
{
    const char *path = getenv("RECOMP_STEP_REPLAY");
    char line[512];
    FILE *f;
    RpSong *cur = NULL;
    int cap = 0;

    if (!path || !*path)
        return;
    f = fopen(path, "r");
    if (!f) {
        fprintf(stderr, "[STEPLOG] RECOMP_STEP_REPLAY: cannot read %s\n", path);
        return;
    }
    while (fgets(line, sizeof line, f)) {
        unsigned fp, held, press;
        int tick;
        double ex;

        if (!strncmp(line, "song ", 5)) {
            char *p = strstr(line, " fp ");
            if (!p || sscanf(p + 4, "%x", &fp) != 1)
                continue;
            s_rp = (RpSong *)realloc(s_rp, (size_t)(s_rp_n + 1) * sizeof *s_rp);
            cur = &s_rp[s_rp_n++];
            memset(cur, 0, sizeof *cur);
            cur->fp = fp;
            cap = 0;
        } else if (cur && line[0] == 'i' && line[1] == ' ' &&
                   sscanf(line + 2, "%d %lf %x %x", &tick, &ex, &held, &press) == 4) {
            if (cur->n == cap) {
                cap = cap ? cap * 2 : 1024;
                cur->ev = (Ev *)realloc(cur->ev, (size_t)cap * sizeof *cur->ev);
            }
            cur->ev[cur->n].tick = tick;
            cur->ev[cur->n].held = (uint8_t)held;
            cur->ev[cur->n].press = (uint8_t)press;
            cur->n++;
        }
    }
    fclose(f);
    fprintf(stderr, "[STEPLOG] replay: %d song(s) in %s\n", s_rp_n, path);
}

/* This frame's input block for player p from the log, as the mask builder
 * would have made it: held arrows' held ticks are now, a press's tick is
 * the logged one. */
static void replay_frame(Player *pl, uint32_t blk, int32_t now)
{
    RpSong *s = &s_rp[pl->replay - 1];
    uint8_t press = 0, live = 0, holdlive = 0;
    int b;

    while (pl->rp_next < s->n && s->ev[pl->rp_next].tick <= now) {
        Ev *e = &s->ev[pl->rp_next++];
        pl->rp_held = e->held;
        press |= e->press;
        for (b = 0; b < 8; b++)
            if (e->press & (1 << b))
                XB32(blk + 0x24u + 4u * (uint32_t)b) = (uint32_t)e->tick;
    }
    for (b = 0; b < 8; b++) {
        if (pl->rp_held & (1 << b))
            XB32(blk + 4u + 4u * (uint32_t)b) = (uint32_t)now;
        if (now - (int32_t)XB32(blk + 0x24u + 4u * (uint32_t)b) < 7)
            live |= (uint8_t)(1 << b);
        if (now - (int32_t)XB32(blk + 4u + 4u * (uint32_t)b) < 0x29)
            holdlive |= (uint8_t)(1 << b);
    }
    XB8(blk) = pl->rp_held;
    XB8(blk + 1u) = live;
    XB8(blk + 2u) = holdlive;
    XB8(blk + 3u) = press;
    if (pl->rp_next >= s->n && press == 0 && pl->rp_held == 0) {
        fprintf(stderr, "[STEPLOG] replay of song %d done\n", pl->replay);
        pl->replay = 0;
    }
}

/* ---- per frame ---- */

static uint32_t chart_fp(uint32_t nb, int32_t count)
{
    uint32_t h = 2166136261u;
    int32_t i;

    for (i = 0; i < count; i++) {
        uint32_t r = nb + (uint32_t)i * 12u, w[3];
        int k;
        w[0] = XB32(r);
        w[1] = XB32(r + 4u);
        w[2] = XB32(r + 8u);
        for (k = 0; k < 12; k++) {
            h ^= ((const uint8_t *)w)[k];
            h *= 16777619u;
        }
    }
    return h;
}

static const char *const k_grades[] = {"none", "Miss", "Almost", "Good", "Great", "Perfect"};

static void song_end(int p, Player *pl, int32_t now)
{
    FILE *f = s_log;

    if (pl->active && f) {
        fprintf(f, "end p%d %d perfect %d great %d good %d almost %d miss %d ok %d ng %d\n",
                p + 1, now, pl->grades[5], pl->grades[4], pl->grades[3], pl->grades[2],
                pl->grades[1] + pl->grades[0], pl->ok, pl->ng);
        fflush(f);
    }
    if (pl->active)
        fprintf(stderr, "[STEPLOG] p%d song over: perfect %d great %d good %d almost %d miss %d ok %d ng %d\n",
                p + 1, pl->grades[5], pl->grades[4], pl->grades[3], pl->grades[2],
                pl->grades[1] + pl->grades[0], pl->ok, pl->ng);
    pl->active = 0;
    pl->replay = 0;
}

static void song_start(int p, Player *pl, uint32_t obj, uint32_t chart, int32_t count,
                       uint32_t fp, int32_t now)
{
    int i, instant = 0, exact = 0, smooth = 0;

    memset(pl, 0, sizeof *pl);
    pl->active = 1;
    pl->obj = obj;
    pl->chart = chart;
    pl->count = count;
    pl->fp = fp;
    pl->last_now = now;
    ddr_options(&instant, &exact, &smooth);
    for (i = 0; i < s_rp_n; i++)
        if (!s_rp[i].used && s_rp[i].fp == fp) {
            s_rp[i].used = 1;
            pl->replay = i + 1;
            fprintf(stderr, "[STEPLOG] p%d: replaying song %d of the log (%d input changes)\n",
                    p + 1, i + 1, s_rp[i].n);
            break;
        }
    if (g_step_logs && log_file())
        fprintf(s_log, "song %u p%d chart %u notes %d fp %08x instant_judge %d exact_timing %d smooth_scroll %d%s\n",
                ++s_songs, p + 1, chart, count, fp, instant, exact, smooth,
                pl->replay ? " (replayed)" : "");
}

static void judge_scan(Player *pl, uint32_t obj, int p, uint32_t nb, int32_t now, FILE *f)
{
    uint32_t presses = obj + 0xC7F4u + (uint32_t)p * 0x61C0u;
    int32_t i;

    /* Taps (and freeze heads) in order: logged once nothing can change them. */
    while (pl->cursor < pl->count) {
        uint32_t r = nb + (uint32_t)pl->cursor * 12u;
        uint8_t m = XB8(r);
        int32_t t = (int32_t)XB32(r + 4u);
        if (!m) {
            pl->cursor++;
            continue;
        }
        if (now < t + 30)
            break;
        {
            uint32_t press = XB32(presses + 4u * (uint32_t)pl->cursor);
            int32_t g = ddr_grade_of(press, (uint32_t)t);
            if (g < -1) g = -1;
            if (g > 4) g = 4;
            pl->grades[g + 1]++;
            if (f) {
                if (press == 0xFFFFFFFFu)
                    fprintf(f, "n %d %d %x -1 - %s\n", pl->cursor, t, m, k_grades[g + 1]);
                else
                    fprintf(f, "n %d %d %x %d %+d %s\n", pl->cursor, t, m, (int32_t)press,
                            (int32_t)press - t, k_grades[g + 1]);
            }
        }
        pl->done[pl->cursor] |= 1;
        pl->cursor++;
    }
    /* Freezes: when they end (the game stores the beat they ended at, at
     * obj+0x108F4; OK when that is at or after the end's beat). */
    for (i = 0; i < pl->cursor; i++) {
        uint32_t r = nb + (uint32_t)i * 12u, hold;
        uint8_t m = XB8(r);
        int32_t j, end = -1, endbeat = 0;
        if ((pl->done[i] & 2) || !(XB8(r + 2u) & 1) || !m)
            continue;
        hold = XB32(obj + 0x108F4u + (uint32_t)p * 0x61C0u + 4u * (uint32_t)i);
        if (hold == 0xFFFFFFFFu)
            continue;
        for (j = i + 1; j < pl->count; j++) {
            uint32_t q = nb + (uint32_t)j * 12u;
            if (XB8(q + 1u) & m) { end = (int32_t)XB32(q + 4u); endbeat = (int32_t)XB32(q + 8u); break; }
            if (XB8(q) & m) break;
        }
        pl->done[i] |= 2;
        if (end < 0)
            continue;
        {
            int ok = (int32_t)hold >= endbeat;
            int32_t at = (int32_t)XB32(obj + 0xE874u + (uint32_t)p * 0x61C0u + 4u * (uint32_t)i);
            if (ok) pl->ok++; else pl->ng++;
            if (f)
                fprintf(f, "f %d %d %d %s %d\n", i, (int32_t)XB32(r + 4u), end, ok ? "OK" : "NG", at);
        }
    }
}

/* After sub_0002D340 has built this frame's input blocks. */
void step_log_frame(uint32_t obj, double exact)
{
    int p;

    if (!obj)
        return;
    for (p = 0; p < PLAYERS; p++) {
        Player *pl = &s_pl[p];
        uint32_t c, nb, fp, blk = obj + 0xC6E4u + (uint32_t)p * 0x44u;
        int32_t count, now;
        FILE *f;

        if (XB32(obj + 0x24u + (uint32_t)p * 0x10u) != 2) {
            if (pl->active)
                song_end(p, pl, pl->last_now);
            continue;
        }
        c = XB32(obj + 0x28u + (uint32_t)p * 0x10u);
        count = (int32_t)XB32(obj + 0x64u + c * 4u);
        if (c > 16u || count <= 0 || count > MAX_NOTES)
            continue;
        nb = obj + 0x6Cu + c * 0x6180u;
        now = (int32_t)XB32(obj + 0xC6D0u);
        if (!pl->active || pl->obj != obj || pl->chart != c || pl->count != count ||
            now < pl->last_now - 150) {
            if (pl->active)
                song_end(p, pl, pl->last_now);
            fp = chart_fp(nb, count);
            song_start(p, pl, obj, c, count, fp, now);
        }
        pl->last_now = now;
        if (pl->replay)
            replay_frame(pl, blk, now);
        f = g_step_logs ? log_file() : NULL;
        if (f) {
            uint8_t held = XB8(blk), press = XB8(blk + 3u);
            if (press || held != pl->held)
                fprintf(f, "i %d %.3f %x %x\n", now, exact, held, press);
        }
        pl->held = XB8(blk);
        judge_scan(pl, obj, p, nb, now, f);
        if (f)
            fflush(f);
    }
}

void step_log_install(void)
{
    const char *v = recomp_config_lookup("RECOMP_STEP_LOGS", "step_logs");
    static char help[1400];

    g_step_logs = !(v && (!strcmp(v, "0") || !strcmp(v, "off")));
    log_dir();
    snprintf(help, sizeof help,
             "Writes what you step in each song, and how each note was judged, to a small text file "
             "per launch in %s (the newest %d are kept). Send the one from a run that went wrong "
             "with a bug report: it can be played back step for step.",
             s_dir, KEEP_LOGS);
    recomp_menu_add_title_debug_option("step_logs", "Save step logs", help, &g_step_logs);
    replay_load();
}
