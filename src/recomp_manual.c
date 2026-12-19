/**
 * Manual function overrides and ICALL diagnostics
 *
 * This file provides:
 *   - recomp_lookup_manual()  : intercept specific Xbox VAs with hand-written code
 *   - recomp_icall_fail_log() : log when an indirect call target can't be resolved
 *   - ICALL trace ring buffer  : globals used by the RECOMP_ICALL macro
 *
 * The recomp pipeline generates an auto-dispatch table (recomp_lookup) that
 * resolves most function addresses. recomp_lookup_manual() is called FIRST,
 * giving you a chance to override any function with a custom implementation.
 *
 * Common reasons to add manual overrides:
 *   - Trace a function to understand call flow (wrap the generated version)
 *   - Fix a function the lifter translated incorrectly
 *   - Stub out a function that crashes (return early, set eax to a safe value)
 *   - Redirect a function to a native implementation (e.g., skip CRT init)
 *   - Intercept D3D/audio calls for custom rendering or sound
 */

#include <stdio.h>
#include <stdint.h>
#include <stddef.h>   /* ptrdiff_t: not in stdlib.h off MSVC */
#include <stdlib.h>   /* getenv, exit: the spin verdict below */
#include <math.h>     /* floor: smooth note scrolling */
#include <string.h>   /* strcmp: RECOMP_ICALL_FATAL */

/* One diagnostic report, one piece.
 *
 * Each report below is a dozen fprintf calls and the CRT takes its lock per
 * call, so with more than one guest thread running the lines interleave in
 * the middle of a report. Dino Crisis 3 runs six workers once it is past its
 * menus, and its log came out like this:
 *
 *   callers: 0x004DB424 <- 0x002705B4 <- 0x002705B4[ICALL] unresolved jump
 *   target 0x41B0B870 -- 1 time(s) (total calls: 6930990)
 *
 * -- two threads' reports spliced together, with a caller list that stops
 * mid-sentence and an address that belongs to neither line as read. These
 * diagnostics exist to be read during exactly the multi-threaded bring-up
 * that breaks them.
 *
 * The CRT exposes the lock these calls were already taking one at a time, so
 * hold it across the whole report instead. */
#if defined(_MSC_VER)
#  define RECOMP_DIAG_LOCK()   _lock_file(stderr)
#  define RECOMP_DIAG_UNLOCK() _unlock_file(stderr)
#elif defined(__unix__) || defined(__APPLE__)
#  define RECOMP_DIAG_LOCK()   flockfile(stderr)
#  define RECOMP_DIAG_UNLOCK() funlockfile(stderr)
#else
#  define RECOMP_DIAG_LOCK()   ((void)0)
#  define RECOMP_DIAG_UNLOCK() ((void)0)
#endif

/* ── ICALL trace ring buffer ───────────────────────────────── */

/*
 * These globals are written by the RECOMP_ICALL macro (defined in
 * recomp_types.h) every time an indirect call is dispatched. When a
 * crash occurs, the VEH handler or recomp_icall_fail_log() can dump
 * the last 16 call targets to help you trace what happened.
 *
 * The runtime owns them: xbox_kernel defines all three in
 * src/kernel/xbox_memory_layout.c, and recomp_types.h declares them extern.
 * Declare, do not define -- a definition here as well is a duplicate symbol,
 * and a project copied from this template failed to link on all three:
 *
 *   xbox_memory_layout.obj : error LNK2005: g_icall_count already defined
 *                            in recomp_manual.obj
 */
extern volatile uint32_t g_icall_trace[16];
extern volatile uint32_t g_icall_trace_idx;
extern volatile uint64_t g_icall_count;

typedef void (*recomp_func_t)(void);

/* ── Register state (defined in xbox_memory_layout.c) ──────── */

/* The guest registers (g_eax, g_esp, g_icall_saved_esp, ...) are fields of
 * one thread-local struct, declared once in recomp_cpu.h, which the lifter
 * copies into gen/ beside the code it describes. Take them from there; never
 * redeclare one here. They used to be redeclared by hand, and a declaration
 * without the thread-local storage class linked and silently read other
 * storage, so every read got 0 -- which is why the log below once reported
 * no call site: not because the guest esp was stale, but because this file
 * was not reading the guest esp at all. The names are macros now, so a
 * redeclaration no longer compiles. */
#include "recomp/gen/recomp_cpu.h"

/* g_eax: recomp_cpu.h. */
/* The guest stack pointer. At the moment an indirect call is refused, the
 * caller has already pushed its guest return address, so the top of the
 * guest stack is the call site -- the one thing the old log did not say. */
/* g_esp: recomp_cpu.h. */
extern ptrdiff_t g_xbox_mem_offset;
/* The lifted code sections, so a value on the guest stack can be told
 * apart from data when naming the callers of a refused call. */
extern uint32_t g_xbox_code_lo;
extern uint32_t g_xbox_code_hi;
/* The esp the dispatch macro captured. Not g_esp, which is stale by the time
 * a refused call is reported. Zero when the title's generated header predates
 * this, and the log then says it has no callers rather than inventing them. */
/* g_icall_saved_esp: recomp_cpu.h. */
/* Which dispatch form was refused: 0 unknown, 1 call, 2 jump. Unknown
 * means this title was lifted before the macros published it. */
/* g_icall_dispatch_form: recomp_cpu.h. */

/* ── Manual function overrides ─────────────────────────────── */

/*
 * Return a function pointer to override the given Xbox VA, or NULL
 * to fall through to the auto-generated dispatch table.
 *
 * This is called on every indirect call (RECOMP_ICALL) and every
 * direct call through the dispatch table, so keep it fast. A chain
 * of if-statements on uint32_t compiles to a simple comparison
 * sequence; for large override tables, consider a sorted array
 * with binary search.
 *
 * Examples of common override patterns:
 *
 *   // Trace wrapper: log entry/exit around the generated function
 *   extern void sub_00012345(void);
 *   static void traced_sub_00012345(void) {
 *       fprintf(stderr, "[TRACE] sub_00012345 entered, eax=0x%08X\n", g_eax);
 *       sub_00012345();
 *       fprintf(stderr, "[TRACE] sub_00012345 returned, eax=0x%08X\n", g_eax);
 *   }
 *
 *   // Stub: skip a function entirely (return 0 in eax)
 *   static void stub_00067890(void) {
 *       g_eax = 0;
 *   }
 *
 *   // Fix: replace a broken lifted function with correct C
 *   static void fixed_sub_000ABCDE(void) {
 *       // Read arguments from stack/registers per calling convention
 *       uint32_t arg1 = g_ecx;
 *       uint32_t arg2 = MEM32(g_esp + 4);
 *       // ... correct implementation ...
 *       g_eax = result;
 *   }
 */
void sub_0002CEE0(void);
void sub_0002D670(void);
void sub_0002D6D0(void);
void sub_0002A320(void);
void sub_000287D0(void);
void sub_0002C1B0(void);
void sub_0007BCB0(void);
void sub_0007BCF0(void);
void sub_0007BA40(void);
void sub_0007ED50(void);
void sub_0007D0C0(void);
void sub_0007D710(void);
void sub_0007A660(void);
void sub_00012B50(void);
void sub_00069BE0(void);
void sub_0006F390(void);
void sub_00020380(void);
void sub_0002C5C0(void);
void sub_0002DF40(void);
void sub_000506C0(void);

recomp_func_t recomp_lookup_manual(uint32_t xbox_va)
{
    /*
     * TODO: Add your overrides here. Examples:
     *
     * if (xbox_va == 0x00012345) return traced_sub_00012345;
     * if (xbox_va == 0x00067890) return stub_00067890;
     * if (xbox_va == 0x000ABCDE) return fixed_sub_000ABCDE;
     */

    /* Smooth note scrolling: the play screen's per-frame song position,
     * below. */
    if (xbox_va == 0x0002CEE0u)
        return sub_0002CEE0;
    /* Judging at the press (instant_judge), below. */
    if (xbox_va == 0x0002D670u)
        return sub_0002D670;
    if (xbox_va == 0x0002D6D0u)
        return sub_0002D6D0;
    if (xbox_va == 0x0002A320u)
        return sub_0002A320;
    if (xbox_va == 0x000287D0u)
        return sub_000287D0;
    /* One assist clap per note (clap_once), below. */
    if (xbox_va == 0x0002C1B0u)
        return sub_0002C1B0;
    /* Edit Mode's animations on time, not frames, below. */
    if (xbox_va == 0x0007BCB0u)
        return sub_0007BCB0;
    if (xbox_va == 0x0007BCF0u)
        return sub_0007BCF0;
    if (xbox_va == 0x0007BA40u)
        return sub_0007BA40;
    if (xbox_va == 0x0007ED50u)
        return sub_0007ED50;
    if (xbox_va == 0x0007D0C0u)
        return sub_0007D0C0;
    if (xbox_va == 0x0007D710u)
        return sub_0007D710;
    if (xbox_va == 0x0007A660u)
        return sub_0007A660;
    /* Screen transitions' feedback effect at 60 Hz, below. */
    if (xbox_va == 0x00012B50u)
        return sub_00012B50;
    /* The dancer's trail at 60 Hz, below. */
    if (xbox_va == 0x00069BE0u)
        return sub_00069BE0;
    /* Song loading at the console's pace, or fast (fast_loading), below. */
    if (xbox_va == 0x00020380u)
        return sub_00020380;
    if (xbox_va == 0x0002C5C0u)
        return sub_0002C5C0;
    if (xbox_va == 0x0006F390u)
        return sub_0006F390;
    /* The life gauge and held-button repeats at their 60 fps speed, below. */
    if (xbox_va == 0x0002DF40u)
        return sub_0002DF40;
    if (xbox_va == 0x000506C0u)
        return sub_000506C0;
    return (recomp_func_t)0;
}

/* ── ICALL failure logging ─────────────────────────────────── */

/*
 * Called when RECOMP_ICALL cannot resolve a target address.
 * This usually means one of:
 *   - A vtable dispatch to an address not in the dispatch table
 *   - A function pointer loaded from uninitialized or corrupt memory
 *   - A kernel thunk address that the bridge doesn't handle
 *
 * During early bring-up you will see many of these. Most are harmless
 * (the ICALL macro pops the dummy return address and continues).
 * Focus on the ones that cause crashes or incorrect behavior.
 */
void recomp_icall_fail_log(uint32_t va)
{
    /*
     * Rate-limited per target, reporting at 1, 10, 100 ...
     *
     * An unresolved target inside a loop is the normal case, not the rare
     * one: Mortal Kombat: Deadly Alliance produced 46843 of these for a
     * single address in one 30-second run, seventeen lines each. That buries
     * every other diagnostic in the log and says nothing the first report did
     * not. The progression is the useful part -- one line says a target was
     * never identified, a run of them says the title is stuck on it.
     */
    enum { SLOTS = 16 };
    static uint32_t seen[SLOTS];
    static uint64_t hits[SLOTS];
    static int count;
    int i;

    for (i = 0; i < count; i++)
        if (seen[i] == va)
            break;
    if (i == count) {
        if (count == SLOTS)
            return;
        seen[count] = va;
        hits[count] = 0;
        count++;
    }
    hits[i]++;
    {
        uint64_t n = hits[i];
        while (n >= 10 && n % 10 == 0)
            n /= 10;
        if (n != 1)
            return;
    }

    RECOMP_DIAG_LOCK();
    fprintf(stderr, "[ICALL] unresolved %starget 0x%08X -- %llu time(s) "
                    "(total calls: %llu)\n",
            g_icall_dispatch_form == 1 ? "call " :
            g_icall_dispatch_form == 2 ? "jump " : "",
            va, (unsigned long long)hits[i],
            (unsigned long long)g_icall_count);
    if (g_icall_dispatch_form == 2 && hits[i] == 1)
        fprintf(stderr, "  a jump, not a call: if this address is inside a "
                        "function rather than at its start, the guest is doing "
                        "its own control flow (a coroutine, a longjmp, or a "
                        "switch arm) and seeding it as a function will not "
                        "help\n");

    /*
     * Who called it. The lifted caller pushed its return address on the guest
     * stack, so code-range values above esp name the chain -- the same scan
     * the memory watchpoints use. It is a heuristic: stale return addresses
     * from earlier frames show up too, and the first entry is the reliable
     * one. It is still the difference between an address with no context and
     * a function to open, which is what an unresolved target needs.
     */
    {
        const uint8_t *stack = (const uint8_t *)g_xbox_mem_offset
                             + g_icall_saved_esp;
        int shown = 0;
        fprintf(stderr, "  callers:");
        for (i = 0; g_xbox_mem_offset && g_icall_saved_esp
                    && i < 160 && shown < 6; i++) {
            uint32_t v;
            memcpy(&v, stack + (size_t)i * 4, sizeof v);
            if (v >= g_xbox_code_lo && v < g_xbox_code_hi) {
                fprintf(stderr, "%s 0x%08X", shown ? " <-" : "", v);
                shown++;
            }
        }
        if (!shown)
            fprintf(stderr, " (none on the stack)");
        fprintf(stderr, "\n");
    }

    /* The recent-target ring buffer, once per address. What ran just before
     * an unresolved call is context for the first report and noise after. */
    if (hits[i] == 1) {
        fprintf(stderr, "  Recent ICALL targets:\n");
        for (i = 0; i < 16; i++) {
            int idx = (g_icall_trace_idx - 16 + i) & 15;
            if (g_icall_trace[idx])
                fprintf(stderr, "    [%2d] 0x%08X\n", i, g_icall_trace[idx]);
        }
    }
    RECOMP_DIAG_UNLOCK();
    fflush(stderr);
}
/* An indirect call whose target is not code: a null or wild function pointer.
 *
 * Skipping these is right -- calling a data address is worse -- but skipping
 * them *silently* is not. They almost always arrive inside a loop, so the
 * symptom is a hang with no output rather than a diagnosable null vtable call.
 *
 * Rate-limited per address: a spin can produce millions of these, and the
 * useful information is which addresses occur, not how often.
 */
void recomp_icall_not_code_log(uint32_t va, uint32_t saved_esp)
{
    /* A power of ten, because the rate limiter above only reaches this
     * function body at 1, 10, 100 ... and the verdict has to land on one of
     * those. A hundred thousand skips of one target is unambiguous: no title
     * makes progress through that. */
    enum { SLOTS = 16, SPIN_VERDICT = 100000 };
    static uint32_t seen[SLOTS];
    static uint64_t hits[SLOTS];
    static int count;
    static int said_it;   /* the verdict below is said once, not once per target */
    int i;

    for (i = 0; i < count; i++)
        if (seen[i] == va)
            break;
    if (i == count) {
        if (count == SLOTS)
            return;
        seen[count] = va;
        hits[count] = 0;
        count++;
    }
    hits[i]++;
    /* Report at 1, 10, 100, 1000 ... rather than once. A single line says a
     * wild pointer was skipped; the progression says it is being skipped in a
     * loop, which is the difference between a curiosity and the reason the
     * title is hung. */
    {
        uint64_t n = hits[i];
        while (n >= 10 && n % 10 == 0)
            n /= 10;
        if (n != 1)
            return;
    }
    {
        /* The call site, read off the guest stack. Without it the log
         * says a wild pointer was skipped but not by whom, and the
         * caller is the only thing that leads anywhere.
         *
         * It comes from the esp the dispatch macro captured, not from
         * g_esp. The lifted call site pushes its return address onto the
         * *local* esp and only syncs g_esp at certain points, so g_esp is
         * stale here -- it read 0 exactly when a null target most needed
         * explaining, which sent three rounds of Jet Set Radio Future
         * chasing inferences instead of a call site. saved_esp is the value
         * before that push, so the return address is the dword below it.
         *
         * Only for the call form. A tail jump pushes no return address, so
         * that dword is whatever the frame happened to leave there: Tony
         * Hawk's Pro Skater 2X reported "from 0x00000008" and then "from
         * 0x00000004" for the same million skipped calls, and both are
         * plainly not code. Printing a number that cannot be an address as
         * though it were the caller is worse than printing nothing, because
         * it is the one field a reader goes to next.
         *
         * So: name the form, and where the top of the stack cannot answer,
         * scan for code-range values the way the unresolved-target logger
         * above does. Stale return addresses from earlier frames come back
         * too and the first is the reliable one, but a list of real code
         * addresses is a place to start and 0x00000008 is not. */
        uint32_t caller = 0;
        if (g_icall_dispatch_form != 2 && saved_esp >= 4 && g_xbox_mem_offset)
            caller = *(const uint32_t *)((const uint8_t *)g_xbox_mem_offset
                                         + (saved_esp - 4));
        if (caller < g_xbox_code_lo || caller >= g_xbox_code_hi)
            caller = 0;
        RECOMP_DIAG_LOCK();
    fprintf(stderr, "[ICALL] target 0x%08X is not code -- skipped "
                        "%llu time(s) via a %s",
                va, (unsigned long long)hits[i],
                g_icall_dispatch_form == 2 ? "jump" : "call");
        if (caller)
            fprintf(stderr, " from 0x%08X", caller);
        fprintf(stderr, " (null or wild function pointer, at call #%llu)\n",
                (unsigned long long)g_icall_count);

        /* The stack scan, once per address: the same heuristic the
         * unresolved-target logger uses, and the only thing that names a
         * caller when the return address is not where it should be. */
        if (hits[i] == 1) {
            const uint8_t *stack = (const uint8_t *)g_xbox_mem_offset
                                 + saved_esp;
            int shown = 0, k;
            fprintf(stderr, "  callers:");
            for (k = 0; g_xbox_mem_offset && saved_esp
                        && k < 160 && shown < 6; k++) {
                uint32_t v;
                memcpy(&v, stack + (size_t)k * 4, sizeof v);
                if (v >= g_xbox_code_lo && v < g_xbox_code_hi) {
                    fprintf(stderr, "%s 0x%08X", shown ? " <-" : "", v);
                    shown++;
                }
            }
            if (!shown)
                fprintf(stderr, " (none on the stack)");
            fprintf(stderr, "\n");
        }

        /* RECOMP_ICALL_FATAL=1: fault here instead of skipping, so the crash
         * handler prints the guest call stack that reached this call.
         *
         * The caller printed above is read from the top of the guest stack,
         * which is right only when the lifted call site pushed a return
         * address there and nothing has since moved esp. When it reads 0 --
         * exactly the case where a null target most needs explaining -- the
         * line says a wild pointer was skipped and nothing about by whom. A
         * deliberate fault costs the run and buys the backtrace. */
        {
            static int fatal = -1;
            if (fatal < 0) {
                const char *v = getenv("RECOMP_ICALL_FATAL");
                fatal = v && *v && strcmp(v, "0") != 0;
            }
            if (fatal) {
                fprintf(stderr, "[ICALL] RECOMP_ICALL_FATAL: faulting here for "
                                "a backtrace\n");
                fflush(stderr);
                *(volatile int *)0 = 1;
            }
        }
    }

    /* Past a certain count this stops being a warning and becomes a verdict.
     *
     * A skipped call sets eax to 0 and returns. Zero is a fine answer for a
     * null function pointer in most code -- it reads as NULL, false, or
     * nothing -- but it is also S_OK, so in COM-shaped code a loop that
     * repeats while the result is non-negative can never leave. Panzer
     * Dragoon Orta hung exactly there, three billion skips in forty seconds,
     * with no frame ever presented.
     *
     * The value is deliberately left alone: there is no return value that is
     * right for both conventions, and guessing failure would break the
     * callers for which zero is correct. What can be fixed is the silence.
     * Say plainly that the title is hung, once, and say what to do about it.
     */
    if (hits[i] == SPIN_VERDICT && !said_it) {
        said_it = 1;
        fprintf(stderr,
            "[ICALL] ^^ this is a hang, not slow progress. One target has been\n"
            "        skipped %d times. The skip returns eax = 0, which is also\n"
            "        S_OK, so a loop testing for a non-negative result will\n"
            "        never exit. Try `py -3 -m tools.seed_from_log <log>` to\n"
            "        recover the target as a function, and read\n"
            "        docs/technical/memory-watchpoints.md for who wrote the\n"
            "        pointer. Set RECOMP_ICALL_SPIN_FATAL=1 to stop here\n"
            "        instead of spinning.\n", SPIN_VERDICT);
        fflush(stderr);
        if (getenv("RECOMP_ICALL_SPIN_FATAL")) {
            fprintf(stderr, "[ICALL] RECOMP_ICALL_SPIN_FATAL is set; exiting.\n");
            fflush(stderr);
            exit(3);
        }
    }
    RECOMP_DIAG_UNLOCK();
    fflush(stderr);
}



/* ── Smooth note scrolling (smooth_scroll; RECOMP_SMOOTH_SCROLL) ──────────
 *
 * sub_0002CEE0 runs once a frame in play and turns the song's sample
 * position into the two numbers the play screen works from: +0xC6D0, the
 * song time in whole 1/150 s ticks (samples * 150 / 44100, less the timing
 * offset at 0x005029ED), and +0xC6D8, the beat position the notes are drawn
 * from (4096 a beat; sub_0002CD60 maps ticks through the BPM table at
 * +0xC36C). Both are coarse by design: a tick is 6.7 ms, and sub_0002CD60
 * drops the low five bits (sar 5 ... shl 5), so the position moves in steps
 * of 32 -- 1/128 of a beat, two lines of the 480-line screen at this speed
 * -- and at 60 Hz in an uneven 2, 2, 4 pattern (measured: the arrow y each
 * frame). On the console that is how the arrows move.
 *
 * Here the original runs first, unchanged, so the tick clock and everything
 * the game derives from it (judgement, the previous-frame fields) are its
 * own. Then +0xC6D8 alone is recomputed from the exact sample position:
 * the same BPM segment sub_0002CD60 picks for the tick, the fraction of the
 * tick it dropped, and no 32-unit rounding. The arrows then move by the
 * song's position at each frame -- evenly at 60 Hz, and at the display's
 * rate above it. smooth_scroll = 0 (or RECOMP_SMOOTH_SCROLL=0) leaves the
 * game's own value. */
extern void sub_0002CEE0_gen(void);
extern void sub_00031B90(void);

#define XB32(va) (*(volatile uint32_t *)((uintptr_t)(uint32_t)(va) + g_xbox_mem_offset))
#define XB8(va)  (*(volatile int8_t *)((uintptr_t)(uint32_t)(va) + g_xbox_mem_offset))
#define XB16(va) (*(volatile int16_t *)((uintptr_t)(uint32_t)(va) + g_xbox_mem_offset))
#define XBF(va)  (*(volatile float *)((uintptr_t)(uint32_t)(va) + g_xbox_mem_offset))

/* Read once at start (ddr_judging_install), then the menu's switch: the
 * "Smooth note scrolling" option in the Emulation tab, and the presets. */
volatile int g_smooth_scroll = -1;

static int smooth_scroll_on(void)
{
    if (g_smooth_scroll < 0) {
        const char *v;
        extern const char *recomp_config_lookup(const char *env_name, const char *key);

        v = recomp_config_lookup("RECOMP_SMOOTH_SCROLL", "smooth_scroll");
        g_smooth_scroll = !(v && (!strcmp(v, "0") || !strcmp(v, "off")));
        fprintf(stderr, "[DDR] smooth note scrolling %s (smooth_scroll)\n",
                g_smooth_scroll ? "on" : "off");
        fflush(stderr);
    }
    return g_smooth_scroll != 0;
}

/* The exact position, written over the game's +0xC6D8 when it can be
 * worked out; otherwise the game's own value is left. */
/* The song time in ticks, not rounded: the sample position again
 * (sub_00031B90: the sound code's "position" command, which the game's own
 * tick is this rounded down), with the registers the original left kept. */
static double song_time_exact(void)
{
    uint32_t save_eax = g_eax, save_ecx = g_ecx, save_edx = g_edx, samples;

    g_esp -= 4;
    XB32(g_esp) = 0;                          /* a return address it pops */
    sub_00031B90();
    samples = g_eax;
    g_eax = save_eax; g_ecx = save_ecx; g_edx = save_edx;
    return (double)samples * 150.0 / 44100.0 - 2.0 * (double)XB8(0x005029EDu);
}

static void smooth_position(uint32_t obj, double exact)
{
    uint32_t tab, n, k, t0, t1;
    int32_t ticks, b0, b1;
    double frac, pos;

    ticks = (int32_t)XB32(obj + 0xC6D0);      /* the game's tick this frame */
    frac = exact - (double)ticks;             /* what the whole tick dropped */
    if (frac < 0.0 || frac >= 1.0)
        return;                               /* held back (no going backwards) */

    /* sub_0002CD60's segment, for the game's own tick. */
    tab = obj + 0xC36Cu;
    if (ticks < (int32_t)XB32(tab + 0x144u))
        return;                               /* before the first: it said 0 */
    n = XB32(tab);
    k = 0;
    while ((int32_t)k < (int32_t)n - 1 &&
           !((int32_t)XB32(tab + 0x144u + 4u * k) <= ticks &&
             ticks < (int32_t)XB32(tab + 0x148u + 4u * k)))
        k++;
    if ((int32_t)k >= (int32_t)n - 1)
        k = n >= 2 ? n - 2 : 0;
    t0 = XB32(tab + 0x144u + 4u * k);
    t1 = XB32(tab + 0x148u + 4u * k);
    b0 = (int32_t)XB32(tab + 4u + 4u * k);
    b1 = (int32_t)XB32(tab + 8u + 4u * k);
    if (t1 == t0)
        return;                               /* a stop: the game's b0 stands */
    pos = (double)b0 + (double)(b1 - b0) * ((double)(ticks - (int32_t)t0) + frac) /
                       (double)((int32_t)t1 - (int32_t)t0);
    XB32(obj + 0xC6D8) = (uint32_t)(int32_t)floor(pos + 0.5);
}

/* The game keeps last frame's position at +0xC6D4 (copied from +0xC6D8 as
 * sub_0002CEE0 starts) and what runs after it -- the song's events, among
 * them the READY! / HERE WE GO! animation -- acts on what the position
 * passed between the two. Where the exact one cannot be worked out (the
 * music cursor a little behind the tick, before the first BPM segment, a
 * stop) the game's own value stays, and that is rounded down to 32: a
 * little below last frame's exact one whenever a frame moves less than 32,
 * which at 360 fps (about 7 a frame at 150 BPM) is most frames. The song
 * then went back a step and came forward over the same point again the
 * next frame, and HERE WE GO! played again mid-song (6, 12, 24 s apart in
 * the test; never at 60 fps, where a frame moves about 40). So the position
 * never goes back by less than a beat: a real jump back (a restart) is
 * whole beats and still goes through. Only from a position this wrote the
 * frame before: a song starts with +0xC6D4 at 0 and its chart less than a
 * beat before it (ABSOLUTE at -4000, .59 at -1056), and held at 0 there the
 * bars stood still until the song reached beat 0, with READY! passed over
 * (the user's Training video, 2026-12-10). */
void exact_timing_frame(uint32_t obj, double exact);   /* below */
static void claim_frame(uint32_t obj);                  /* below */
extern volatile int g_step_logs;                        /* step_log.c */
static double g_frame_exact;                            /* this frame's song time, for the step log */

void sub_0002CEE0(void)
{
    static int32_t last_out;                  /* the position this wrote last frame */
    static uint32_t last_obj;
    static int have_last;
    uint32_t obj = g_esi;
    extern uint32_t g_play_obj_seen;          /* below: the judging hooks' song time */
    extern volatile int g_exact_timing;
    int32_t prev, now;
    double exact = 0.0;
    int smooth = smooth_scroll_on();

    g_play_obj_seen = obj;
    sub_0002CEE0_gen();                       /* the game's own, and its ret */
    if (smooth || g_exact_timing || g_step_logs)
        exact = song_time_exact();            /* once a frame, for all three */
    g_frame_exact = exact;
    claim_frame(obj);
    if (g_exact_timing)
        exact_timing_frame(obj, exact);
    if (!smooth)
        return;
    smooth_position(obj, exact);
    prev = (int32_t)XB32(obj + 0xC6D4u);
    now = (int32_t)XB32(obj + 0xC6D8u);
    if (have_last && obj == last_obj && prev == last_out && now < prev && prev - now < 4096)
        XB32(obj + 0xC6D8u) = (uint32_t)prev;
    last_out = (int32_t)XB32(obj + 0xC6D8u);
    last_obj = obj;
    have_last = 1;
}

/* ── Judging at the press (instant_judge; RECOMP_INSTANT_JUDGE) ───────────
 *
 * How the game judges a step (times in its 1/150 s ticks, +0xC6D0 of the
 * play object): each note's press is a dword at obj+0xC7F4+player*0x61C0+
 * note*4, -1 for none. sub_0002D670(eax=press, ecx=note) grades press -
 * note: Perfect (4) within +-5, Great (3) -14..+12, Good (2) -20..+18, Boo
 * (1) -24..+28, else 0; -1 for no press or one more than 24 early.
 * sub_0002D810, the press handler, grades a press now against each note in
 * reach and, when the note's arrows are down and that grade beats the
 * stored press's, stores now in its place. sub_0002D6D0(eax=press, ecx=note,
 * edx=now) says the judgement is final: not before the note, then once now
 * is past the stored grade's window (5, 12, 18, 28 ticks), so once no later
 * press could beat it. The score, the judgement counts, the combo and the
 * Challenge Mode checks are worked out from the stored presses every frame,
 * each only for final judgements.
 *
 * So on the console the best press before a note stands -- mashing can
 * turn a Good into a Perfect -- and a hit shows only when it is final: a
 * Perfect 33 ms after its note, a Boo 187 ms after.
 *
 * On, as ITGMania and the arcade games judge: the first press inside a
 * note's window is final at once and is not replaced, so a hit shows when
 * it is pressed. The windows are the game's own. Two hooks, both wrapping
 * the game's code: sub_0002D6D0 answers "final" for a stored press that
 * grades Boo or better, and sub_0002D670, called from the press handler for
 * the stored press (return address 0x0002D8AE), answers Perfect for any
 * graded press, so no later press beats it. A miss (the handler stores note
 * + 29) grades 0 and keeps the game's own rule. */
extern void sub_0002D670_gen(void);
extern void sub_0002D6D0_gen(void);

static volatile int g_instant_judge;

/* The play object, as sub_0002CEE0 last saw it (esi there): the song time a
 * stored press is compared with. A press is only made once the song has
 * reached it. The attract demo stores its presses ahead (each note's at
 * note + 11 while the note is still 40 ticks off); taken as made, they had
 * every demo arrow judged, hidden and flashed as soon as it came on. */
uint32_t g_play_obj_seen;                    /* set in sub_0002CEE0 */



static int press_made(uint32_t press)
{
    return press != 0xFFFFFFFFu && g_play_obj_seen &&
           (int32_t)(press - XB32(g_play_obj_seen + 0xC6D0u)) <= 0;
}

/* ── Exact step timing (exact_timing; RECOMP_EXACT_TIMING) ─────────────────
 *
 * The game's times are whole ticks, rounded down: a note's (its record's +4)
 * from its beat (+8, 1,024 a beat) through the chart's tempo points
 * (obj+0xC36C: count, beats at +4, ticks at +0x144), and a press's from the
 * song's sample position. sub_0002D670 grades their difference against
 * whole-tick windows, so where a window ends moves by up to a tick (6.7 ms)
 * from note to note: notes fall on whole ticks only where a beat is a whole
 * number of ticks (a BPM dividing 9,000), and presses almost never do
 * (measured over 1,183 notes in four songs: stored - exact in (-1, 0], mean
 * -0.48). The arcade games' "magic BPM" is the same thing in frames.
 *
 * On, a press is graded from the exact times instead. Each frame keeps the
 * song time unrounded (sub_0002CEE0). When the press handler (sub_0002D810)
 * stores a press -- seen at its call to sub_0002D6D0 after the store, return
 * address 0x0002D9CD, with the press's slot in ebx and the note's index and
 * the note list at [esp+0x24] and [esp+0x2C] of its frame -- the press's
 * exact time and the note's are kept, by (note tick, press tick). Every
 * grade of that pair, wherever the game asks for it, is then taken from
 * those. The windows are the game's own, at the edges its rounding puts
 * them on average: a whole-tick test "-5..+5" passes exactly half the time
 * at 5.5 ticks, so Perfect is -5.5..+5.5 (+-36.7 ms), Great -14.5..+12.5,
 * Good -20.5..+18.5, Boo -24.5..+28.5. A press not recorded this way (the
 * attract demo's, which it stores ahead; one from before the option was
 * turned on) keeps the game's own grade. */
volatile int g_exact_timing;

#define EXACT_SLOTS   (4u * 0x1870u)         /* press slots: 4 players x 6,256 notes */
#define EXACT_MAP     65536u                 /* (note tick, press tick) -> exact times */
static int32_t  g_slot_tick[EXACT_SLOTS];    /* the tick each slot's press was kept at */
static struct { uint64_t key; float note, press; } g_exact_map[EXACT_MAP];
static double   g_exact_now;                 /* this frame's song time, unrounded */
static int32_t  g_exact_tick = 0x7FFFFFFF;   /* the game's tick for it */

static void exact_clear(void)
{
    memset(g_exact_map, 0, sizeof g_exact_map);
    memset(g_slot_tick, 0xFF, sizeof g_slot_tick);
}

void exact_timing_frame(uint32_t obj, double exact)
{
    int32_t tick = (int32_t)XB32(obj + 0xC6D0u);

    if (tick < g_exact_tick - 150)            /* a new song (or the same again) */
        exact_clear();
    /* The game's tick is never behind the last one (it holds it); the music
     * cursor can be. Keep the exact time inside the tick the game uses. */
    if (exact < (double)tick)
        exact = (double)tick;
    else if (exact >= (double)tick + 1.0)
        exact = (double)tick + 0.999;
    g_exact_now = exact;
    g_exact_tick = tick;
}

/* A note's exact time from its beat, or its own tick if that cannot be
 * worked out (then nothing changes for it). */
static double note_exact(uint32_t obj, uint32_t rec)
{
    uint32_t tab = obj + 0xC36Cu, n = XB32(tab), k;
    int32_t beat = (int32_t)XB32(rec + 8u), tick = (int32_t)XB32(rec + 4u);

    for (k = 0; n >= 2 && n < 80 && k + 1 < n; k++) {
        int32_t b0 = (int32_t)XB32(tab + 4u + 4u * k), b1 = (int32_t)XB32(tab + 8u + 4u * k);
        int32_t t0 = (int32_t)XB32(tab + 0x144u + 4u * k), t1 = (int32_t)XB32(tab + 0x148u + 4u * k);
        if (b1 > b0 && beat >= b0 && (beat < b1 || k + 2 == n)) {
            double x = (double)t0 + (double)(beat - b0) * (double)(t1 - t0) / (double)(b1 - b0);
            /* The game's tick is this rounded down; anything else is not
             * what was measured, so the game's own stands. */
            return (x >= (double)tick && x < (double)tick + 1.0) ? x : (double)tick;
        }
    }
    return (double)tick;
}

static uint32_t exact_hash(uint64_t key)
{
    key *= 0x9E3779B97F4A7C15ull;
    return (uint32_t)(key >> 48) & (EXACT_MAP - 1u);
}

static void exact_put(uint32_t note, uint32_t press, double nx, double px)
{
    uint64_t key = ((uint64_t)note << 32 | press) + 1u;
    uint32_t h = exact_hash(key), i;

    for (i = 0; i < 64u; i++, h = (h + 1u) & (EXACT_MAP - 1u))
        if (!g_exact_map[h].key || g_exact_map[h].key == key) {
            g_exact_map[h].key = key;
            g_exact_map[h].note = (float)nx;
            g_exact_map[h].press = (float)px;
            return;
        }
}

/* The exact grade of (press, note), when that press was kept: 1 and the
 * grade (sub_0002D670's values) in *grade; 0 otherwise. */
static int exact_grade(uint32_t press, uint32_t note, int32_t *grade)
{
    uint64_t key = ((uint64_t)note << 32 | press) + 1u;
    uint32_t h = exact_hash(key), i;
    double d;

    if (!g_exact_timing || press == 0xFFFFFFFFu)
        return 0;
    for (i = 0; i < 64u; i++, h = (h + 1u) & (EXACT_MAP - 1u)) {
        if (!g_exact_map[h].key)
            return 0;
        if (g_exact_map[h].key == key)
            break;
    }
    if (i == 64u)
        return 0;
    d = (double)g_exact_map[h].press - (double)g_exact_map[h].note;
    *grade = d < -24.5 ? -1
           : (d >= -5.5 && d < 5.5)   ? 4
           : (d >= -14.5 && d < 12.5) ? 3
           : (d >= -20.5 && d < 18.5) ? 2
           : (d < 28.5)               ? 1 : 0;
    return 1;
}

/* The grade the game gives (press, note): exact when it was kept, else its
 * own whole-tick one. */
static int32_t grade_of(uint32_t press, uint32_t note)
{
    int32_t g, d;

    if (exact_grade(press, note, &g))
        return g;
    if (press == 0xFFFFFFFFu)
        return -1;
    d = (int32_t)(press - note);
    return d < -24 ? -1 : (d >= -5 && d <= 5) ? 4 : (d >= -14 && d <= 12) ? 3
         : (d >= -20 && d <= 18) ? 2 : (d <= 28) ? 1 : 0;
}

/* For step_log.c. */
int32_t ddr_grade_of(uint32_t press, uint32_t note)
{
    return grade_of(press, note);
}

void ddr_options(int *instant, int *exact, int *smooth)
{
    *instant = g_instant_judge != 0;
    *exact = g_exact_timing != 0;
    *smooth = smooth_scroll_on();
}

/* The game's input blocks for the frame (sub_0002D340, between the song
 * time and the press handler; the play object is its argument): the step
 * log records them, or a replay sets them (step_log.c). */
extern void sub_0002D340_gen(void);
void step_log_frame(uint32_t obj, double exact);

/* ── Double on two controllers: both buttons of an arrow (both_buttons;
 * RECOMP_BOTH_BUTTONS) ──────────────────────────────────────────────────────
 *
 * Every arrow is on the D-pad and on a face button. With one controller a
 * player, the game takes the new presses from the pad's own records of them,
 * so each button counts. In Double it works them out from the arrows held
 * (sub_0002F470), where the two are one: with one down, pressing the other
 * is nothing, and its note is missed (18 taps of X under a held D-pad Left
 * made one press). On, the pads' records are read for Double too, when it is
 * played on two controllers (layout 0 at 0x005029F6; on one controller the
 * two buttons are different arrows). Only arrows the game has as held count,
 * which keeps its limit of four at once. */
volatile int g_both_buttons = 1;

static uint8_t pad_new_presses(uint32_t port)
{
    static const uint8_t dpad[4] = { 4u, 2u, 1u, 8u }, face[4] = { 2u, 0u, 3u, 1u };
    uint32_t pad = 0x0041AE48u + port * 0x9Cu, k;
    uint8_t out = 0;

    if (port >= 4u)
        return 0;
    for (k = 0; k < 4u; k++)                  /* as sub_0002F370 and its three likes */
        if ((XB16(pad + 0x14u) & dpad[k]) ||
            (XB32(pad + 0x98u) != 2u && XB8(pad + 0x1Eu + face[k])))
            out |= (uint8_t)(1u << k);
    return out;
}

static void double_second_buttons(uint32_t obj)
{
    extern void sub_0002D2B0(void);           /* the press's rumble: (obj), player in esi */
    uint32_t p, i, now, esi;
    uint8_t extra;

    if (!g_both_buttons || !obj || !XB32(obj + 0x20u) || XB8(0x005029F6u) != 0)
        return;
    extra = (uint8_t)(pad_new_presses(XB32(0x005018E4u)) |
                      pad_new_presses(XB32(0x005018E8u)) << 4);
    now = XB32(obj + 0xC6D0u);
    for (p = 0; extra && p < 4u; p++) {
        uint32_t blk = obj + 0xC6E4u + p * 0x44u;
        uint8_t had = XB8(blk + 3u), add;

        if (XB32(obj + 0x24u + p * 0x10u) != 2u)
            continue;
        add = (uint8_t)(extra & XB8(blk) & ~had);
        if (!add)
            continue;
        XB8(blk + 3u) = (uint8_t)(had | add);      /* pressed now */
        XB8(blk + 1u) = (uint8_t)(XB8(blk + 1u) | add);  /* in the last 7 ticks */
        for (i = 0; i < 8u; i++)
            if (add & (1u << i))
                XB32(blk + 0x24u + 4u * i) = now;
        if (!had && XB8(0x005029F7u) == 1u) {
            esi = g_esi;
            g_esp -= 4; XB32(g_esp) = obj;
            g_esp -= 4; XB32(g_esp) = 0;      /* a return address its ret pops */
            g_esi = p;
            sub_0002D2B0();
            g_esp += 4;
            g_esi = esi;
        }
    }
}

void sub_0002D340(void)
{
    uint32_t obj = XB32(g_esp + 4u);

    sub_0002D340_gen();
    double_second_buttons(obj);
    step_log_frame(obj, g_frame_exact);
}

/* ── Sound Options' EFFECT: the music's equalizer (RECOMP_MUSIC_EQ=0: off) ──
 *
 * With EFFECT on, the console plays the music's three voices (copies of one
 * buffer) into mix bins 17/18, 19/20 and 21/22 instead of the front speakers
 * (sub_0005BAE0: L in edx, R in ecx, the voice in ax, which copy at [esp+4];
 * the switch is 0x004FF770). The disc's DSP image (DDRxDSP.bin) runs a filter
 * on each bin, and adds all three to the front speakers. recompose does not
 * run the DSP, so the fronts lost the music.
 *
 * The filters are known: sub_0005B8D0 sets them from the sliders through
 * XAudioSetEffectData, whose arithmetic is the usual peaking equalizer
 * (A = 10^(dB/40), alpha = sin w sinh(1/2Q)), from the records at
 *   0x00446DD8 low, 0x00446DA4 mid, 0x00446D70 high: type, Hz, dB, Q
 * (100 Hz Q 0.95, 2500 Hz Q 0.6, 12000 Hz Q 1; dB is the slider's number).
 * The dB are taken from the sliders' last values instead (0x00446D64 low,
 * D60 mid, D5C high): the records start at +6, -26 and -26, and the game
 * leaves them so while the sliders are still at the 0 it starts them with.
 *
 * Here the first copy plays alone, to the speakers EFFECT off gives it and
 * the reverb and LFE it has with EFFECT on, and its samples go through the
 * three filters side by side. The other two stay silent: as three host
 * voices they could drift apart by samples, and their sum would be hollow.
 * The sum is divided by three, so sliders at 0 sound as loud as EFFECT off.
 * Added up as they are the three would be 9.5 dB louder and past full scale;
 * whether the console is that loud was not checked. The filters' shape is the
 * console's. The rear speakers get the filtered music too, not the dry one. */
extern void sub_0005BAE0_gen(void);
extern void sub_0014F37A(void);              /* IDirectSoundBuffer_SetMixBinVolumes */
extern void hle_dsound_set_pcm_filter(float (*filter)(uint32_t iface, void *pcm, uint32_t frames,
                                                      uint32_t channels, uint32_t bits,
                                                      uint32_t rate));

enum { EQ_VOICES = 8 };
static volatile uint32_t g_eq_voice[EQ_VOICES];     /* the voices with it on */

static int music_eq_on(void)
{
    static int on = -1;
    if (on < 0) {
        const char *v = getenv("RECOMP_MUSIC_EQ");
        on = !(v && !strcmp(v, "0"));
    }
    return on;
}

static void eq_mark(uint32_t iface, int on)
{
    int i, spare = -1;

    for (i = 0; i < EQ_VOICES; i++) {
        if (g_eq_voice[i] == iface) {
            if (!on) g_eq_voice[i] = 0;
            return;
        }
        if (!g_eq_voice[i]) spare = i;
    }
    if (on && spare >= 0)
        g_eq_voice[spare] = iface;
}

typedef struct { float b0, b1, b2, a1, a2; } EqBand;

static void eq_band(EqBand *f, double hz, double db, double q, double rate)
{
    double a = pow(10.0, db * 0.025), w = 6.283185307179586 * hz / rate;
    double alpha = sin(w) * sinh(1.0 / (2.0 * q)), n = 1.0 / (1.0 + alpha / a);

    f->b0 = (float)((1.0 + alpha * a) * n);
    f->b1 = f->a1 = (float)(-2.0 * cos(w) * n);
    f->b2 = (float)((1.0 - alpha * a) * n);
    f->a2 = (float)((1.0 - alpha / a) * n);
}

/* On recompose's sound thread. */
static float music_eq(uint32_t iface, void *pcm, uint32_t frames, uint32_t channels,
                      uint32_t bits, uint32_t rate)
{
    static const uint32_t rec[3] = { 0x00446DD8u, 0x00446DA4u, 0x00446D70u };
    static const uint32_t slider[3] = { 0x00446D64u, 0x00446D60u, 0x00446D5Cu };
    static struct { float db[3], gain; uint32_t rate; EqBand band[3]; float z[3][2][2]; } st[EQ_VOICES];
    int16_t *s = (int16_t *)pcm;
    uint32_t i, c, k, n;
    float db[3], top = 1.0f, scale;

    for (n = 0; n < EQ_VOICES && g_eq_voice[n] != iface; n++)
        ;
    if (!iface || n == EQ_VOICES || bits != 16u || channels < 1u || channels > 2u || rate < 30000u)
        return 1.0f;
    for (k = 0; k < 3u; k++) {
        db[k] = (float)(int32_t)XB32(slider[k]);
        if (!(db[k] > -40.0f)) db[k] = -40.0f;
        if (db[k] > 24.0f) db[k] = 24.0f;
    }
    if (st[n].rate != rate || memcmp(st[n].db, db, sizeof db)) {
        for (k = 0; k < 3u; k++) {
            float peak = (float)pow(10.0, db[k] / 20.0);
            if (peak > top) top = peak;
            eq_band(&st[n].band[k], XBF(rec[k] + 4u), db[k], XBF(rec[k] + 12u), rate);
        }
        st[n].gain = (top + 2.0f) / 3.0f;     /* the most a band's peak adds */
        st[n].rate = rate;
        memcpy(st[n].db, db, sizeof db);
    }
    scale = 1.0f / (3.0f * st[n].gain);
    for (i = 0; i < frames; i++)
        for (c = 0; c < channels; c++, s++) {
            float x = (float)*s, sum = 0.0f;
            for (k = 0; k < 3u; k++) {
                const EqBand *f = &st[n].band[k];
                float *z = st[n].z[k][c], y = f->b0 * x + z[0];
                z[0] = f->b1 * x - f->a1 * y + z[1];
                z[1] = f->b2 * x - f->a2 * y;
                sum += y;
            }
            sum *= scale;
            *s = (int16_t)(sum > 32767.0f ? 32767 : sum < -32768.0f ? -32768 : lrintf(sum));
        }
    return st[n].gain;
}

void sub_0005BAE0(void)
{
    uint32_t voice = g_eax & 0xFFFFu, left = g_edx, right = g_ecx, copy = XB32(g_esp + 4u);
    uint32_t iface = 0, esp;
    uint8_t fx = XB8(0x004FF770u);
    int on = fx && copy != 0xFFFFFFFFu && music_eq_on();

    if (voice != 0xFFu) {
        uint32_t table = XB32(0x00446E18u + 4u * (voice & 3u));
        iface = table ? XB32(table + (voice >> 2) * 0x44u) : 0u;
    }
    if (on)
        XB8(0x004FF770u) = 0;                 /* placed as with EFFECT off: the first */
    sub_0005BAE0_gen();                       /* copy to the fronts, the others nowhere */
    XB8(0x004FF770u) = fx;
    if (!iface)
        return;
    on = on && copy == 0u;
    eq_mark(iface, on);
    if (!on)
        return;
    /* The levels the original gives the reverb (3 dB under the left) and the
     * LFE bin with EFFECT on; the table was just filled for this voice. */
    XB32(0x001DCA5Cu) = (int32_t)left - 300 < -10000 ? (uint32_t)-10000 : left - 300u;
    XB32(0x001DCA64u) = right;
    XB32(0x001DCA54u) = (uint32_t)-10000;     /* bin 18, which the original leaves on */
    esp = g_esp;
    g_esp -= 4; XB32(g_esp) = 0x001DCB10u;
    g_esp -= 4; XB32(g_esp) = iface;
    g_esp -= 4; XB32(g_esp) = 0;              /* a return address its ret pops */
    sub_0014F37A();
    g_esp = esp;
}

/* ── Movie pictures to the screen, natively (xmv_native.c) ───────────────
 *
 * sub_000D4C8E (stdcall, 9 arguments, ret 0x24) converts a decoded XMV
 * picture's YUV 4:2:0 macroblocks into the movie's A8R8G8B8 surface. The
 * lifted MMX/SSE loop was ~40% of the movie cost on Challenge Mode's menus;
 * xmv_native.c does the same arithmetic in native SSE. RECOMP_XMV_NATIVE=0
 * runs the lifted one; RECOMP_XMV_CHECK=1 runs both and compares every
 * pixel (the native result into a buffer, the lifted one into the surface,
 * which keeps the lifted picture). */
/* The decoder's hot leaves (IDCT, loop filters, ...): the lifted code with
 * its registers kept in locals, made at build time by scripts/gen_xmv_fast.py
 * (see there). RECOMP_XMV_FAST=0 runs the lifted functions as generated. */
static int xmv_fast_on(void)
{
    static int on = -1;
    if (on < 0) {
#ifdef DDR_HAVE_XMV_FAST
        const char *v = getenv("RECOMP_XMV_FAST");
        on = !(v && !strcmp(v, "0"));
#else
        on = 0;
#endif
        fprintf(stderr, "[XMV] decoder leaves: %s\n", on ? "register-cached copies" : "lifted");
        fflush(stderr);
    }
    return on;
}

/* Spelled out for the lifter, which finds a wrap by this line: */
extern void sub_000D6DF2_gen(void);
extern void sub_000D7AFE_gen(void);
extern void sub_000D7CCC_gen(void);
extern void sub_000D88CC_gen(void);
extern void sub_000D86CD_gen(void);
extern void sub_000D7A79_gen(void);

#ifdef DDR_HAVE_XMV_FAST
#define XMV_FAST(addr)                                                  \
    extern void sub_##addr##_gen(void);                                   \
    void sub_##addr##_fast(void);                                         \
    void sub_##addr(void)                                                 \
    {                                                                     \
        if (xmv_fast_on()) sub_##addr##_fast(); else sub_##addr##_gen();  \
    }
#else
#define XMV_FAST(addr)                                                    \
    extern void sub_##addr##_gen(void);                                   \
    void sub_##addr(void) { (void)xmv_fast_on(); sub_##addr##_gen(); }
#endif
XMV_FAST(000D6DF2)
XMV_FAST(000D7AFE)
XMV_FAST(000D7CCC)
XMV_FAST(000D88CC)
XMV_FAST(000D86CD)
XMV_FAST(000D7A79)

extern void sub_000D4C8E_gen(void);
void ddr_xmv_argb(uint32_t mbx, uint32_t mby, const uint8_t *y, const uint8_t *u,
                  const uint8_t *v, uint32_t width, uint32_t height, uint8_t *dst,
                  uint32_t pitch);

#define XMV_HOST(va) ((uint8_t *)((uintptr_t)(uint32_t)(va) + g_xbox_mem_offset))

void sub_000D4C8E(void)
{
    static int native = -1, check = -1;
    static unsigned long calls, bad_calls, bad_pixels;
    uint32_t a[9], i;

    if (native < 0) {
        const char *v = getenv("RECOMP_XMV_NATIVE");
        const char *c = getenv("RECOMP_XMV_CHECK");
        native = !(v && !strcmp(v, "0"));
        check = c && *c && strcmp(c, "0") != 0;
        fprintf(stderr, "[XMV] picture conversion: %s%s\n", native ? "native" : "lifted",
                check ? " (checked against the lifted one)" : "");
        fflush(stderr);
    }
    for (i = 0; i < 9; i++)
        a[i] = XB32(g_esp + 4u + 4u * i);
    /* RECOMP_XMV_HASH=1: an FNV hash of each decoded picture's planes, to
     * compare the decoder's output between two runs (RECOMP_XMV_FAST=0/1). */
    {
        static int hash = -1;
        static unsigned long pics;
        if (hash < 0) {
            const char *h = getenv("RECOMP_XMV_HASH");
            hash = h && *h && strcmp(h, "0") != 0;
        }
        if (hash) {
            uint32_t ysz = a[0] * 16u * a[1] * 16u, k, fnv = 2166136261u;
            const uint8_t *py = XMV_HOST(a[2]), *pu = XMV_HOST(a[3]), *pv = XMV_HOST(a[4]);
            for (k = 0; k < ysz; k++) { fnv ^= py[k]; fnv *= 16777619u; }
            for (k = 0; k < ysz / 4u; k++) { fnv ^= pu[k]; fnv *= 16777619u; fnv ^= pv[k]; fnv *= 16777619u; }
            fprintf(stderr, "[XMV] pic %lu %08X\n", ++pics, fnv);
        }
    }
    if (!native) {
        sub_000D4C8E_gen();
        return;
    }
    if (check) {
        uint32_t w = a[5], h = a[6], pitch = a[8], r, c;
        uint8_t *mine = (uint8_t *)malloc((size_t)pitch * h);
        unsigned long bad = 0;

        if (!mine) {
            sub_000D4C8E_gen();
            return;
        }
        ddr_xmv_argb(a[0], a[1], XMV_HOST(a[2]), XMV_HOST(a[3]), XMV_HOST(a[4]),
                     w, h, mine, pitch);
        sub_000D4C8E_gen();                       /* the lifted one, into the surface */
        for (r = 0; r < h; r++)
            for (c = 0; c < w; c++) {
                uint32_t p0, p1;
                memcpy(&p0, mine + r * pitch + c * 4, 4);
                memcpy(&p1, XMV_HOST(a[7]) + r * pitch + c * 4, 4);
                if (p0 != p1) {
                    if (bad_pixels + bad < 8)
                        fprintf(stderr, "[XMV] check: pixel (%u,%u) native %08X lifted %08X\n",
                                c, r, p0, p1);
                    bad++;
                }
            }
        free(mine);
        calls++;
        if (bad) {
            bad_calls++;
            bad_pixels += bad;
        }
        if (calls % 200 == 1 || bad)
            fprintf(stderr, "[XMV] check: %lu pictures (%ux%u), %lu with differences, %lu pixels differ\n",
                    calls, w, h, bad_calls, bad_pixels);
        return;
    }
    ddr_xmv_argb(a[0], a[1], XMV_HOST(a[2]), XMV_HOST(a[3]), XMV_HOST(a[4]),
                 a[5], a[6], XMV_HOST(a[7]), a[8]);
    g_esp += 4u + 0x24u;                          /* its ret 0x24 */
}

/* After the press handler may have stored a press (its call to
 * sub_0002D6D0 that follows, return address 0x0002D9CD): keep a newly
 * stored one's exact times. */
static void exact_note_press(void)
{
    uint32_t obj = g_play_obj_seen, slot = g_ebx, sp = g_esp + 4u;   /* the handler's frame */
    uint32_t base, idx, rec, press;

    if (!obj || g_exact_tick == 0x7FFFFFFF)
        return;
    base = obj + 0xC7F4u;
    if (slot < base || slot >= base + 4u * EXACT_SLOTS || ((slot - base) & 3u))
        return;
    idx = (slot - base) / 4u;
    press = XB32(slot);
    if ((int32_t)press != g_exact_tick || g_slot_tick[idx] == g_exact_tick)
        return;                               /* not stored now, or already kept */
    /* A miss: the handler stores note + 29 when the note has gone by, which
     * is this tick on the frame it goes by. Only a press it graded Boo or
     * better (at most 28 after) is a press. */
    if ((int32_t)(press - g_ecx) > 28)
        return;
    rec = XB32(sp + 0x2Cu) + 12u * XB32(sp + 0x24u);
    if (XB32(rec + 4u) != g_ecx)
        return;                               /* not the note asked about: leave it */
    g_slot_tick[idx] = g_exact_tick;
    exact_put(g_ecx, press, note_exact(obj, rec), g_exact_now);
}

/* One press, one note (judging at the press). The press handler checks a
 * press against every note in reach whose arrows are in the "pressed" mask,
 * and an arrow stays in that mask for 7 ticks; a press it grades Good or
 * Almost is not used up. So one step can be stored for two notes on the
 * same arrow: at 90 BPM a 16th note is 25 ticks, and a step 1-4 ticks late
 * for one is 21-24 early for the next, an Almost. On the console that
 * stored Almost is beaten by the real step for the second note; judging at
 * the press, the first grade is final, so the Almost stood and broke the
 * combo (the user's Sana Mollete Ne Ente, 2026-12-01).
 *
 * So, judging at the press: each arrow remembers which press a note took
 * (its last-pressed tick, obj+0xC708+player*0x44+4*arrow, as the handler
 * left it). A later note storing a press on an arrow whose press was already
 * taken is put back as it was, before the game calls it final, as ITGMania
 * gives a step to one note. Seen at the handler's sub_0002D6D0 call after
 * the store (return 0x0002D9CD; slot in ebx), with what the slot held before
 * from its sub_0002D670 call on the stored press (return 0x0002D8AE). */
static uint32_t g_claim_prev_slot, g_claim_prev_val;
static uint32_t g_claim[4][8];
static int32_t g_claim_tick = 0x7FFFFFFF;

static void claim_frame(uint32_t obj)
{
    int32_t tick = (int32_t)XB32(obj + 0xC6D0u);

    if (tick < g_claim_tick - 150)            /* a new song: no press is anyone's */
        memset(g_claim, 0xFF, sizeof g_claim);
    g_claim_tick = tick;
}

static void press_claim(void)
{
    uint32_t obj = g_play_obj_seen, slot = g_ebx, sp = g_esp + 4u;
    uint32_t base, off, p, press, rec, timers;
    uint8_t m;
    int b, taken = 0;

    if (!obj || slot != g_claim_prev_slot)
        return;
    base = obj + 0xC7F4u;
    if (slot < base || slot >= base + 4u * 0x61C0u || ((slot - base) & 3u))
        return;
    off = slot - base;
    p = off / 0x61C0u;
    press = XB32(slot);
    if (press == g_claim_prev_val || press != XB32(obj + 0xC6D0u))
        return;                               /* not stored just now */
    if ((int32_t)(press - g_ecx) > 28)
        return;                               /* the miss marker, not a press */
    rec = XB32(sp + 0x2Cu) + 12u * XB32(sp + 0x24u);
    if (XB32(rec + 4u) != g_ecx)
        return;
    m = (uint8_t)XB8(rec);
    timers = obj + 0xC708u + p * 0x44u;
    for (b = 0; b < 8; b++)
        if ((m & (1 << b)) && g_claim[p][b] == XB32(timers + 4u * (uint32_t)b))
            taken = 1;
    /* The nearest note on these arrows gets the step, as in ITGMania: not
     * this one while another note sharing an arrow, not judged yet and in
     * its window, is nearer (the earlier one on a tie). The handler offers a
     * step to the notes in order and a jump takes it only once all its
     * arrows are down, so the first arrow of a jump went to the next note
     * on that arrow when that one was in reach: Right at 5807 for the
     * Left+Right jump at 5807 was taken by the Right at 5829, 22 early, an
     * Almost; the jump then lost its Right too (the user's ORION.78,
     * Challenge Mode HEAVY 5, 2026-12-01). The step stays live for 7 ticks,
     * so the nearer note can still take it. */
    if (!taken) {
        uint32_t chart = XB32(obj + 0x28u + p * 0x10u);
        uint32_t nb = obj + 0x6Cu + chart * 0x6180u, slots = base + p * 0x61C0u;
        int32_t count = (int32_t)XB32(obj + 0x64u + chart * 4u);
        int32_t idx = (int32_t)((off % 0x61C0u) / 4u), j, d;
        int32_t mine = abs((int32_t)(press - g_ecx));

        for (j = idx - 1; j >= 0 && !taken; j--) {
            d = (int32_t)(press - XB32(nb + 12u * (uint32_t)j + 4u));
            if (d > 28)
                break;                        /* past every window from here back */
            if ((XB8(nb + 12u * (uint32_t)j) & m) && XB32(slots + 4u * (uint32_t)j) == 0xFFFFFFFFu
                    && d >= -24 && abs(d) <= mine)
                taken = 1;
        }
        for (j = idx + 1; j < count && !taken; j++) {
            d = (int32_t)(press - XB32(nb + 12u * (uint32_t)j + 4u));
            if (d < -24)
                break;                        /* not in reach yet, nor any after */
            if ((XB8(nb + 12u * (uint32_t)j) & m) && XB32(slots + 4u * (uint32_t)j) == 0xFFFFFFFFu
                    && abs(d) < mine)
                taken = 1;
        }
    }
    if (taken) {
        XB32(slot) = g_claim_prev_val;        /* that press was another note's */
        g_eax = g_claim_prev_val;
        return;
    }
    for (b = 0; b < 8; b++)
        if (m & (1 << b))
            g_claim[p][b] = XB32(timers + 4u * (uint32_t)b);
}

void sub_0002D6D0(void)
{
    if (g_instant_judge && XB32(g_esp) == 0x0002D9CDu)
        press_claim();
    if (g_exact_timing && XB32(g_esp) == 0x0002D9CDu)
        exact_note_press();
    /* edx is the song time it is asked about: a press after it is the
     * demo's, still to come. */
    if (g_instant_judge && g_eax != 0xFFFFFFFFu && (int32_t)(g_eax - g_edx) <= 0) {
        if (grade_of(g_eax, g_ecx) >= 1) {    /* graded Boo or better */
            g_edx -= g_ecx;                   /* as the original leaves it */
            g_eax = 1;                        /* al = 1: final */
            g_esp += 4;                       /* its ret */
            return;
        }
    }
    sub_0002D6D0_gen();
}

void sub_0002D670(void)
{
    uint32_t ret = XB32(g_esp), press = g_eax, note = g_ecx;
    int32_t g;

    if (ret == 0x0002D8AEu) {                 /* the handler's stored press, before any store */
        g_claim_prev_slot = g_ebx;
        g_claim_prev_val = press;
    }
    sub_0002D670_gen();
    if (exact_grade(press, note, &g))
        g_eax = (uint32_t)g;                  /* exact step timing: the kept times */
    if (!g_instant_judge)
        return;
    if (ret == 0x0002D8AEu && (int32_t)g_eax >= 1 && press_made(press))
        g_eax = 4;                            /* the stored press stands */
    else if (ret == 0x0002A649u)
        g_eax = 0;                            /* no note-timed flash: drawn below */
}

/* The hit flash (arrow_flash, texture at 0x004FF580) is drawn by
 * sub_0002A320, which also draws freeze arrows. For a tap note judged
 * Perfect or Great it draws the flash over the receptor while the song
 * time is from the note to 20 ticks after it: t = (now - note) * 0.05,
 * scale 1 + 0.3t, alpha 255 - 255t, colour FFFF80 (Perfect) or 00FFC0
 * (Great). Its note loop stops at the first note still to come, so on the
 * console a press before the note flashes when the note arrives.
 *
 * Judging at the press, the same flash is drawn from the press instead: the
 * game's own is turned off above (sub_0002D670 answers "no grade" to the
 * flash's call, return address 0x0002A649), and after sub_0002A320 runs,
 * each tap note pressed 0-20 ticks ago is drawn as it would draw it, with t
 * from the press, through the same sprite call (sub_00028740) and, in mode
 * 6 (0x00501844), the second copy between sub_0002A290 and sub_0002A2F0. */
extern void sub_0002A320_gen(void);
extern void sub_00028740(void);
extern void sub_0002A290(void);
extern void sub_0002A2F0(void);

static uint32_t flash_sprite(uint32_t col, uint32_t first_arg, float scale)
{
    uint32_t s;

    memcpy(&s, &scale, 4);
    g_esp -= 4; XB32(g_esp) = s;
    g_esp -= 4; XB32(g_esp) = 6;              /* the flash's sprite */
    g_esp -= 4; XB32(g_esp) = first_arg;
    g_esp -= 4; XB32(g_esp) = 0;              /* a return address its ret pops */
    g_ecx = 0;
    g_ebx = 6;
    g_edi = col;
    sub_00028740();
    g_esp += 12;                              /* the caller's add esp, 0xc */
    return g_eax;
}

static void flash_colour(uint32_t v, uint32_t argb)
{
    if (!v)
        return;
    XB32(v + 0x20) = argb; XB32(v + 0x40) = argb;
    XB32(v + 0x60) = argb; XB32(v + 0x80) = argb;
    *(volatile uint8_t *)((uintptr_t)(v + 0x0Bu) + g_xbox_mem_offset) = 2;
}

static void flash_call_col(void (*fn)(void), uint32_t col)
{
    g_esp -= 4; XB32(g_esp) = 0;
    g_ecx = col;
    fn();
}

static void flash_at_press(uint32_t player, uint32_t first_arg, uint32_t obj, uint32_t cols)
{
    uint32_t chart = XB32(obj + player * 16u + 0x28u);
    int32_t n = (int32_t)XB32(obj + chart * 4u + 0x64u), i;
    uint32_t notes = obj + chart * 0x6180u + 0x6Cu;
    uint32_t presses = obj + player * 0x61C0u + 0xC7F4u;
    int32_t now = (int32_t)XB32(obj + 0xC6D0u);
    uint32_t r[8];

    r[0] = g_eax; r[1] = g_ecx; r[2] = g_edx; r[3] = g_ebx;
    r[4] = g_esp; r[5] = g_ebp; r[6] = g_esi; r[7] = g_edi;
    for (i = 0; i < n; i++) {
        uint32_t rec = notes + 12u * (uint32_t)i, press, a, col;
        int32_t note = (int32_t)XB32(rec + 4u), age;
        uint8_t mask = (uint8_t)XB8(rec), flags = (uint8_t)XB8(rec + 2u);
        float t, scale;
        int grade;

        if (note > now + 30)
            break;
        if (!mask || (flags & 1u))
            continue;                         /* freeze arrows: the game's own */
        press = XB32(presses + 4u * (uint32_t)i);
        if (press == 0xFFFFFFFFu)
            continue;
        age = now - (int32_t)press;
        if (age < 0 || age > 20)
            continue;
        grade = grade_of(press, (uint32_t)note);
        if (grade != 4 && grade != 3)
            continue;
        t = (float)age * 0.05f;
        scale = t * 0.3f + 1.0f;
        a = (uint32_t)(int32_t)((double)t * 255.0);
        for (col = 0; col < cols && col < 8u; col++) {
            int mode6;
            if (!(mask & (1u << col)))
                continue;
            mode6 = XB32(0x00501844u) == 6u;
            if (!(mode6 && XB8(obj + 0x24F8Cu))) {
                flash_colour(flash_sprite(col, first_arg, scale),
                             (~a << 24) | (grade == 4 ? 0xFFFF80u : 0x00FFC0u));
                if (!mode6)
                    continue;
            }
            flash_call_col(sub_0002A290, col);
            flash_colour(flash_sprite(col, XB32(obj + 0x24F9Cu), scale),
                         (~(uint32_t)(int32_t)((double)t * 192.0) << 24) | 0xFFFF40u);
            flash_call_col(sub_0002A2F0, col);
        }
    }
    g_eax = r[0]; g_ecx = r[1]; g_edx = r[2]; g_ebx = r[3];
    g_esp = r[4]; g_ebp = r[5]; g_esi = r[6]; g_edi = r[7];
}

/* The judged arrow. sub_0002A7D0 draws each tap note's arrows; one that
 * has reached the receptor (distance <= 0) it colours by its grade:
 * Perfect or Great 00FFFFFF (gone), Good or Boo fading from half, none
 * opaque -- in display modes 0, 2 and 3 ([[0x001DB10C]]). One still on its
 * way gets sub_000287D0 instead (the appearance modifiers), so a note hit
 * early stays in sight until it reaches the receptor.
 *
 * Judging at the press, a Perfect or Great arrow goes when it is pressed,
 * as in ITGMania: after sub_000287D0 for that call (return address
 * 0x0002AAFB), it gets the colour the game gives it at the receptor. From
 * sub_0002A7D0's frame: the press at [esp+0x18] + [esp+0x10], the note at
 * [esp+0x24] + 12 * [esp+0x20] (not ebp: g_ebp is not the caller's ebp
 * inside a callee here -- it read a stack address); the sprite is esi.
 * Good and Boo stay as the game shows them, which does not hide them at
 * the receptor either. */
extern void sub_000287D0_gen(void);

void sub_000287D0(void)
{
    uint32_t ret = XB32(g_esp), v = g_esi;

    sub_000287D0_gen();
    if (ret == 0x0002AAFBu && g_instant_judge && v) {
        uint32_t sp = g_esp, mode = XB32(XB32(0x001DB10Cu));
        uint32_t rec = XB32(sp + 0x24u) + 12u * XB32(sp + 0x20u);   /* notes + 12 * index */
        uint32_t press = XB32(XB32(sp + 0x18u) + XB32(sp + 0x10u));
        int32_t g = press_made(press) ? grade_of(press, XB32(rec + 4u)) : 0;

        if ((g == 4 || g == 3) && (mode == 0 || mode == 2 || mode == 3)) {
            XB32(v + 0x20) = 0x00FFFFFFu; XB32(v + 0x40) = 0x00FFFFFFu;
            XB32(v + 0x60) = 0x00FFFFFFu; XB32(v + 0x80) = 0x00FFFFFFu;
        }
    }
}

void sub_0002A320(void)
{
    uint32_t player = g_ecx, sp = g_esp;
    uint32_t first_arg = XB32(sp + 4u), obj = XB32(sp + 8u), cols = XB32(sp + 12u);

    sub_0002A320_gen();
    if (g_instant_judge)
        flash_at_press(player, first_arg, obj, cols);
}

/* ── One assist clap per note (clap_once; RECOMP_CLAP_ONCE) ──────────────
 *
 * sub_0002C1B0 runs once a frame in play and makes the Assist sounds (play
 * object in esi). For the clap (sound 0x28, through sub_00031EC0, when
 * sub_000507D0 says the clap is on) it walks the first playing player's
 * chart -- chart index [obj + 0x28 + 16*p] for the first p of four with
 * [obj + 0x24 + 16*p] == 2; count [obj + 0x64 + 4*chart]; notes from
 * obj + 0x6C + chart * 0x6180, 12 bytes each: +0 the arrows (byte), +4 the
 * time in ticks -- and claps for the first note with arrows whose time is
 * in prev + 5 <= t <= cur + 5, with cur the song tick (+0xC6D0) and prev
 * last frame's (+0xC6CC). Both ends count. The tick is 1/150 s, so a note
 * on the frame's last tick was clapped again next frame (prev + 5 == t);
 * and above 150 fps the tick stays put for frames on end (prev == cur), each
 * clapping again. Measured, claps per note: 1-2 at 60 fps (a third of notes
 * twice, 16.7 ms apart), 3-4 at 360, ~11 uncapped, each a new voice from the
 * game's pool of 11, stacked and the pool used up.
 *
 * With clap_once (default on) the window is prev + 5 < t <= cur + 5: each
 * note claps on the one frame that reaches it, at any frame rate. Notes at
 * t == prev + 5, clapped by an earlier frame, have their arrows byte cleared
 * for the call and put back after it; nothing else in the function reads
 * them (the beat ticks 0x26/0x27 and sound 0x35 use other data). */
extern void sub_0002C1B0_gen(void);

volatile int g_clap_once = -1;

static int clap_once_on(void)
{
    if (g_clap_once < 0) {
        extern const char *recomp_config_lookup(const char *env_name, const char *key);
        const char *v = recomp_config_lookup("RECOMP_CLAP_ONCE", "clap_once");

        g_clap_once = !(v && (!strcmp(v, "0") || !strcmp(v, "off")));
        fprintf(stderr, "[DDR] assist clap %s (clap_once)\n",
                g_clap_once ? "once per note" : "as the console does");
        fflush(stderr);
    }
    return g_clap_once != 0;
}

/* ── Assist sounds on time under Audio sync ─────────────────────────────
 *
 * With recompose's audio_sync on, the song tick (+0xC6D0, from the music's
 * play cursor) is where the listener is: the cursor is moved back by the
 * output's lag, ~90 ms here. The clap and the metronome are started when
 * that tick reaches their note or beat and are then heard that same lag
 * later, so each one landed ~90 ms after the note it marks (measured: claps
 * 89-92 ms later against the music than with audio_sync off). Here the
 * function sees both ticks moved forward by the lag
 * (hle_dsound_heard_lag_ms, 0 with audio_sync off), rounded to whole ticks,
 * and put back after: it starts each sound the lag early, heard on the note,
 * where it was before audio_sync. Last frame's window end is remembered, so
 * a lag that drifts by a tick neither repeats nor skips a note. Nothing
 * else in the function reads the two ticks (sound 0x35 uses +0xC6E0). */
void sub_0002C1B0(void)
{
    enum { MAX_HELD = 8 };
    extern double hle_dsound_heard_lag_ms(void);
    static uint32_t last_obj, last_cur, last_cur_ahead;
    uint32_t obj = g_esi, held_at[MAX_HELD], cur0 = 0, prev0 = 0;
    int8_t held_val[MAX_HELD];
    int held = 0, i, moved = 0;

    if (obj) {
        double lag = hle_dsound_heard_lag_ms();
        uint32_t ahead = lag > 0.0 && lag < 500.0 ? (uint32_t)(lag * 0.15 + 0.5) : 0u;
        uint32_t cur, prev;

        cur0 = XB32(obj + 0xC6D0u);
        prev0 = XB32(obj + 0xC6CCu);
        cur = cur0 + ahead;
        prev = prev0 + ahead;
        if (obj == last_obj && prev0 == last_cur && (int32_t)(last_cur_ahead - prev0) >= 0 &&
            (int32_t)(last_cur_ahead - prev0) <= 150)
            prev = last_cur_ahead;          /* carry on from last frame's end */
        if ((int32_t)(cur - prev) < 0)
            cur = prev;                     /* the lag fell: wait for it */
        last_obj = obj;
        last_cur = cur0;
        last_cur_ahead = cur;
        if (cur != cur0 || prev != prev0) {
            XB32(obj + 0xC6D0u) = cur;
            XB32(obj + 0xC6CCu) = prev;
            moved = 1;
        }
    }
    if (clap_once_on() && obj) {
        uint32_t prev = XB32(obj + 0xC6CCu) + 5u, p, chart, n, notes, j;

        for (p = 0; p < 4u && XB32(obj + 0x24u + 16u * p) != 2u; p++)
            ;
        if (p < 4u) {
            chart = XB32(obj + 0x28u + 16u * p);
            n = chart < 8u ? XB32(obj + 0x64u + 4u * chart) : 0u;
            notes = obj + 0x6Cu + chart * 0x6180u;
            for (j = 0; j < n && held < MAX_HELD; j++) {
                uint32_t t = XB32(notes + 12u * j + 4u);
                if ((int32_t)t < (int32_t)prev) continue;
                if (t != prev) break;
                if (XB8(notes + 12u * j)) {
                    held_at[held] = notes + 12u * j;
                    held_val[held++] = XB8(notes + 12u * j);
                    XB8(notes + 12u * j) = 0;
                }
            }
        }
    }
    sub_0002C1B0_gen();
    for (i = 0; i < held; i++)
        XB8(held_at[i]) = held_val[i];
    if (moved) {
        XB32(obj + 0xC6D0u) = cur0;
        XB32(obj + 0xC6CCu) = prev0;
    }
}

/* ── Edit Mode animations on time, not frames ───────────────────────────
 *
 * Edit Mode's state is one object at 0x004FE850 (sub_0007B290 returns it).
 * Its frame (sub_00079AC0) calls, once a frame:
 *  - sub_0007BCB0, or sub_0007BCF0 when [esi+0x17] is set: the chart's
 *    scroll. Moving the cursor sets the 16-bit offset +0xAC to the step's
 *    height (0x20) and +0xAE to 4 (sub_0007ED50); each call moves +0xAC
 *    toward its rest by [+0x15] * [+0xAE] px (BCB0 toward 0, BCF0 toward a
 *    point from [+0x15] and [+0x9D], clamped there).
 *  - sub_0007BA40 (also at 0x000793A2): bytes +0x7D (to 0x20 or 0, by 1)
 *    and +0x2C (toward 0x10, 0x20 or 0x30 by 1-2), by [+0x15].
 * Counted in frames, a scroll step took 8 frames: 133 ms at the console's
 * 60 Hz, ~2 ms uncapped (the user's videos: 16 frames of a 120 fps capture
 * on xemu, 2 here at ~1,100 fps).
 *
 * Here they run at 60 calls a second of the guest clock (stopped while the
 * menu holds the game). The scroll moves by the whole pixels due at 60 Hz
 * since the last frame, the remainder kept, by calling the stepper with
 * +0xAE set to that many and putting it back after; BCB0 does not clamp, so
 * a step past 0 is stopped at 0. sub_0007BA40 is called as many times as 60
 * Hz frames have passed. At 60 fps each is called once a frame as before;
 * above it the scroll moves a pixel at a time, at the console's speed. */

/* 60 Hz frames of the guest clock (stopped while the menu holds the game)
 * since *last: 1 on the first call, and 1 after a gap of more than 6 (the
 * effect starting again, not a long frame). */
static double frames_60(int64_t *last)
{
    extern int64_t xbox_KeQueryPerformanceCounter(void);    /* LARGE_INTEGER */
    extern int64_t xbox_KeQueryPerformanceFrequency(void);
    int64_t now = xbox_KeQueryPerformanceCounter(), f = xbox_KeQueryPerformanceFrequency();
    double d = 1.0;

    if (*last && f > 0)
        d = (double)(now - *last) * 60.0 / (double)f;
    *last = now;
    return d < 0.0 ? 0.0 : d > 6.0 ? 1.0 : d;
}

/* Run a lifted body n times (0 included) where its caller made one call.
 * The body's ret pops the return address the caller pushed (esp += 4): a
 * call skipped pops it here, and each call after the first pushes it again.
 * esi, the object these bodies work on, is put back before each, and
 * before(i), when given, runs before call i. */
static void call_body(void (*gen)(void), int n, void (*before)(int))
{
    uint32_t ret = XB32(g_esp), esi = g_esi;
    int i;

    if (n <= 0) {
        g_esp += 4;
        return;
    }
    for (i = 0; i < n; i++) {
        if (i) {
            g_esp -= 4;
            XB32(g_esp) = ret;
        }
        g_esi = esi;
        if (before)
            before(i);
        gen();
    }
}

extern void sub_0007BCB0_gen(void);
extern void sub_0007BCF0_gen(void);
extern void sub_0007BA40_gen(void);

enum { EDIT_OBJ = 0x004FE850u };

static void edit_scroll(void (*step_gen)(void), int to_zero)
{
    static int64_t last;
    static double rem;
    int8_t step = XB8(EDIT_OBJ + 0xAEu);
    int16_t before = XB16(EDIT_OBJ + 0xACu), after;
    double px = step * frames_60(&last) + rem;
    int k = (int)floor(px + 0.5);

    if (k > 127)
        k = 127;
    rem = px - k;
    if (step <= 0) {
        call_body(step_gen, 1, NULL);       /* not one of its scrolls: as it was */
        return;
    }
    if (k <= 0) {
        call_body(step_gen, 0, NULL);       /* no whole pixel due yet */
        return;
    }
    XB8(EDIT_OBJ + 0xAEu) = (int8_t)k;
    call_body(step_gen, 1, NULL);
    XB8(EDIT_OBJ + 0xAEu) = step;
    after = XB16(EDIT_OBJ + 0xACu);
    if (to_zero && ((before > 0 && after < 0) || (before < 0 && after > 0)))
        XB16(EDIT_OBJ + 0xACu) = 0;
    if (after == before)
        rem = 0.0;                          /* at rest: nothing owed */
}

void sub_0007BCB0(void) { edit_scroll(sub_0007BCB0_gen, 1); }
void sub_0007BCF0(void) { edit_scroll(sub_0007BCF0_gen, 0); }

/* Whole 60 Hz frames due on one clock. A frame of about 1/60 s is always one,
 * so that jitter at 60 fps cannot turn 1, 1 into 0, 2. */
typedef struct { int64_t last; double due; } EditClock;

static int edit_ticks(EditClock *c)
{
    double d = frames_60(&c->last);
    int n;

    if (d > 0.9 && d < 1.1)
        return 1;
    c->due += d;
    n = (int)floor(c->due + 0.5);
    if (n < 0)
        n = 0;
    c->due -= n;
    return n;
}

/* Edit Mode's input, sub_0007ED50, once a frame in the chart. It counts in
 * calls: [0x005203EC], the right trigger held (the marker set at 0, all
 * markers cleared past 30); +0x98, an arrow held (a freeze arrow from 24);
 * the left stick up/down, a measure a call; [obj], calls to wait after the
 * tool menu (10). It also takes no input while +0x2C is between zoom levels,
 * which needs sub_0007BA40 to step after every call: with that alone at 60 Hz
 * a held stick went through the middle level before the zoom began.
 *
 * So it runs at 60 Hz, and BA40 and the caller's +0x98 count with it. A frame
 * with a new press runs it at once, for no added latency and because a press
 * is seen on one frame only; the next one is then due that much later. */
extern void sub_0007ED50_gen(void);
extern void sub_0007D0C0_gen(void);
extern void sub_0007D710_gen(void);
extern void sub_0007A660_gen(void);

static int g_edit_n = 1;                    /* 60 Hz frames this frame stands for */

static int edit_new_press(void)
{
    uint32_t port = XB32(0x0050183Cu), pad = 0x0041AE48u + port * 0x9Cu;

    if (port > 3u)
        return 1;
    return XB16(pad + 0x14u) || XB32(pad + 0x1Eu) || XB32(pad + 0x22u);
}

void sub_0007ED50(void)
{
    static EditClock clock;

    g_edit_n = edit_ticks(&clock);
    if (!g_edit_n && edit_new_press()) {
        g_edit_n = 1;
        clock.due -= 1.0;
    }
    if (!g_edit_n)
        g_eax = 0;                          /* nothing chosen */
    call_body(sub_0007ED50_gen, g_edit_n ? 1 : 0, NULL);
}

void sub_0007BA40(void)
{
    static EditClock clock;

    if (XB32(g_esp) == 0x00079E78u) {       /* in the chart, after sub_0007ED50 */
        if (!g_edit_n)
            XB32(EDIT_OBJ + 0x98u) -= 1u;   /* the caller adds 1 next */
        call_body(sub_0007BA40_gen, g_edit_n, NULL);
        return;
    }
    call_body(sub_0007BA40_gen, edit_ticks(&clock), NULL);
}

/* The arrows' flash while recording (+0xC8, eight bytes down by 1 a call). */
void sub_0007D0C0(void)
{
    static EditClock clock;

    call_body(sub_0007D0C0_gen, edit_ticks(&clock), NULL);
}

/* QUANTIZE on the marked part: +0x71, eight calls, then it is done. */
void sub_0007D710(void)
{
    static EditClock clock;

    call_body(sub_0007D710_gen, edit_ticks(&clock), NULL);
}

/* Playing or recording the chart: the wait before the music (+0xB0, up by 1
 * a frame to 120) and the fade +0xC6 (down by 15) are counted inside it, so
 * a count made on a frame with no 60 Hz frame due is taken back. */
void sub_0007A660(void)
{
    static EditClock clock;
    int n = edit_ticks(&clock);
    uint32_t wait = XB32(EDIT_OBJ + 0xB0u);
    uint8_t fade = (uint8_t)XB8(EDIT_OBJ + 0xC6u);

    sub_0007A660_gen();
    if (n)
        return;
    if (XB32(EDIT_OBJ + 0xB0u) == wait + 1u)
        XB32(EDIT_OBJ + 0xB0u) = wait;
    if ((uint8_t)XB8(EDIT_OBJ + 0xC6u) == (uint8_t)(fade - 15u))
        XB8(EDIT_OBJ + 0xC6u) = (int8_t)fade;
}

/* ── Screen transitions' feedback effect at 60 Hz ──────────────────────
 *
 * Changing screens, sub_00030980 starts a transition on the renderer
 * object 0x004FF8F0: mode +0x1A44 from a counter that cycles 0-5
 * ([0x00520154]), length +0x1A48 (1.0 s), start +0x1A4C (s); a snapshot
 * of the old screen goes to the 512x512 texture +0x1A40. The frame
 * (sub_000121A0) blends the snapshot over the new screen by the time-based
 * progress t, a cross-fade that is right at any rate (mode 0). Modes 1-5
 * also call sub_00012B50 each frame while 0 < t < 1, which draws the
 * snapshot into itself: once whole, then again at alpha 0.5 moved by v (a
 * slide down/up/left/right, or a zoom turned 2 degrees in mode 5), v being
 * the frame's milliseconds ([0x0043E274], from sub_00050710's clock) times
 * a factor. The move is scaled by time but the half blend and the 2 degree
 * turn are per frame, so uncapped the old screen smeared and spun away in a
 * fraction of the second (the user's ddrultramix-transition-bug.mp4).
 *
 * Here sub_00012B50 runs once per 60 Hz frame of the guest clock, 0 or more
 * times a frame, each with [0x0043E274] set to the console's 16-17 ms. */
extern void sub_00012B50_gen(void);

static double g_fb_ms_due;

static void fb_step_ms(int i)
{
    int ms;

    (void)i;
    g_fb_ms_due += 1000.0 / 60.0;
    ms = (int)g_fb_ms_due;
    g_fb_ms_due -= ms;
    XB32(0x0043E274u) = (uint32_t)ms;
}

void sub_00012B50(void)
{
    static int64_t last;
    static double due;
    uint32_t delta = XB32(0x0043E274u);
    int n;

    due += frames_60(&last);
    n = (int)floor(due + 0.5);
    due -= n;
    if (n > 6)
        n = 6;
    call_body(sub_00012B50_gen, n, fb_step_ms);
    XB32(0x0043E274u) = delta;
}

/* ── The life gauge at its 60 fps speed ─────────────────────────────────
 *
 * sub_0002DF40 (from sub_00020990, every way to play a song; arg the play
 * object 0x001E9B28) works out each player's life again every frame (+0x129A4
 * + p * 0x61C0, 0-1000, from +0x129A0 and the judged notes) and moves the
 * gauge's shown value +0x129A8 toward it by gap * frame ms * 3 / 1000 (6 /
 * 1000 under 280), whole numbers, but by at least 1 a frame. At 60 fps a small
 * change took a few hundred ms to fill in; uncapped, 1 a frame of ~1 ms, it
 * jumped there at once.
 *
 * Here it runs once per 60 Hz frame of the guest clock (0 or more a frame),
 * each with [0x0043E274] set to the console's 16-17 ms, as sub_00012B50
 * does. Life is worked out from scratch each run, so it is at most a 60 Hz
 * frame behind. */
extern void sub_0002DF40_gen(void);

static double g_life_ms_due;

static void life_step_ms(int i)
{
    int ms;

    (void)i;
    g_life_ms_due += 1000.0 / 60.0;
    ms = (int)g_life_ms_due;
    g_life_ms_due -= ms;
    XB32(0x0043E274u) = (uint32_t)ms;
}

void sub_0002DF40(void)
{
    static EditClock clock;
    uint32_t delta = XB32(0x0043E274u);
    int n = edit_ticks(&clock);

    if (n > 6)
        n = 6;
    call_body(sub_0002DF40_gen, n, life_step_ms);
    XB32(0x0043E274u) = delta;
}

/* ── Held-button repeats at their 60 fps rhythm ─────────────────────────
 *
 * The menus' held-direction repeat (sub_0002E9D0, 0002EA50, 0002EAD0,
 * 0002EB50: the song wheel and other lists), a screen-step wait
 * (sub_00034AF0) and an Edit Mode timer (sub_00082830) use the timer pool at
 * 0x00502B70 (16 of: on, interval ms, start ms). sub_000506C0 (eax = timer,
 * ecx = ms) starts one at now; it is due once now - start >= interval, and a
 * repeat starts it again at the frame it fired. So at 60 fps an interval
 * waits for whole frames: the song wheel's 60 ms repeat (after 500 ms,
 * table 0x001DB11C) took 4 frames, 66.7 ms, 15 songs a second; uncapped it
 * took 60 ms, and held 3 s the wheel ran about 4 songs further.
 *
 * Here the interval is the whole 60 Hz frames it waited at 60 fps, less 1 ms
 * for the clock's whole-ms jitter: at 60 (and 30) fps it fires on the same
 * frame as before, above 60 at the same time. */
extern void sub_000506C0_gen(void);

void sub_000506C0(void)
{
    uint32_t ms = g_ecx;

    if (ms > 0u && ms < 0x00100000u) {
        uint32_t frames = (ms * 60u + 999u) / 1000u;
        uint32_t frame_ms = frames * 1000u / 60u;

        g_ecx = frame_ms > 0u ? frame_ms - 1u : ms;
    }
    sub_000506C0_gen();
}

/* ── The dancer's trail at 60 Hz ─────────────────────────────────────────
 *
 * In play, the background effect (sub_0006B4D0, object in ebp) draws the
 * dancer into a 640x480 target +0x11C over last frame's copy +0x120, shows
 * it, and when +0x15D is set calls sub_00069BE0 (eax = object) to copy
 * +0x11C into +0x120 under a texture factor of alpha +0x13C (0.7): the copy
 * is the trail, faded once a frame. At 360 fps it faded six times as fast
 * and its ghosts sat 1/360 s apart, a short smear behind the dancer.
 *
 * Here the copy is made once per 60 Hz frame of the guest clock; on frames
 * between, the dancer is drawn over the same copy as on the console. Below
 * 60 fps it is made once a frame, as before (a second copy would be the
 * same picture). */
extern void sub_00069BE0_gen(void);

void sub_00069BE0(void)
{
    static int64_t last;
    static double due;
    int n;

    due += frames_60(&last);
    n = (int)floor(due + 0.5);
    due -= n;
    call_body(sub_00069BE0_gen, n > 1 ? 1 : n, NULL);
}

/* ── Song loading on time, or as fast as possible (fast_loading) ─────────
 *
 * Every song (Game Mode, Training, Workout, Edit's test play...) is played by
 * the scene sub_00020990(states, slot). Before play (its state 5) it draws
 * the song's title card every frame and takes one step of the state it is in:
 * 1 loads the song (sub_0006F390, ~52 steps), 2 sets the stage up
 * (sub_00020380, five parts, 27 steps), 3 starts play and 4 (sub_0002C5C0)
 * waits for the music to be buffered or ~0.5 s. At 60 Hz that is ~1.6 s;
 * uncapped (~2,000 fps) the card flashed for ~0.1 s.
 *
 * The three step functions are wrapped, not the scene: skipping the scene on
 * a frame skips the card's drawing too (it flickered to black uncapped).
 * Off (the console's pace): each is run once per 60 Hz frame of the guest
 * clock, 0 or more a frame, so the card lasts as long at any frame rate. On:
 * each is run until its part is done or 8 ms of the frame have gone, so the
 * card is still drawn while the load goes as fast as the PC reads. A skipped
 * call returns 0, "not yet", as each does. sub_0006F390 is also called by
 * another scene (0x00031763, the loader at [0x0052015C], 9 steps at start-up).
 *
 * Measured (Training, .59, scripted; ms of the game's clock, 60 Hz /
 * uncapped): the song load ends at 27,721 / 27,683 ms (it took ~0.9 s less
 * uncapped before); the stage, 27 steps, 437 / 425 ms. State 4 still ends
 * sooner uncapped (25 ms against 234): the music is buffered a piece per
 * frame elsewhere, which this leaves alone, so the card is ~0.2 s shorter
 * there. With fast_loading the song starts ~0.9 s sooner at 60 Hz. */
extern void sub_0006F390_gen(void);
extern void sub_00020380_gen(void);
extern void sub_0002C5C0_gen(void);
volatile int g_fast_loading = -1;

static int fast_loading_on(void)
{
    if (g_fast_loading < 0) {
        extern const char *recomp_config_lookup(const char *env_name, const char *key);
        const char *v = recomp_config_lookup("RECOMP_FAST_LOADING", "fast_loading");
        g_fast_loading = v && (!strcmp(v, "1") || !strcmp(v, "on"));
    }
    return g_fast_loading;
}

/* Run a lifted step function as loading wants it, where its caller made one
 * call: the return address handled as in call_body, eax/ebx/esi/edi (the
 * register arguments these take) put back before each run, stopping once
 * finished() says so. */
static void load_steps(void (*gen)(void), int64_t *last, double *due, int (*finished)(void))
{
    extern int64_t xbox_KeQueryPerformanceCounter(void);
    extern int64_t xbox_KeQueryPerformanceFrequency(void);
    uint32_t ret = XB32(g_esp), eax = g_eax, ebx = g_ebx, esi = g_esi, edi = g_edi;
    int64_t t0 = 0, budget = 0;
    int i, n;

    if (fast_loading_on()) {
        t0 = xbox_KeQueryPerformanceCounter();
        budget = xbox_KeQueryPerformanceFrequency() / 125;   /* 8 ms */
        n = 1 << 30;
        *last = 0;
        *due = 0.0;
    } else {
        *due += frames_60(last);
        n = (int)floor(*due + 0.5);
        *due -= n;
        if (n > 6)
            n = 6;
    }
    if (n <= 0) {
        g_esp += 4;
        g_eax = 0;
        return;
    }
    for (i = 0; i < n; i++) {
        if (i) {
            g_esp -= 4;
            XB32(g_esp) = ret;
        }
        g_eax = eax;
        g_ebx = ebx;
        g_esi = esi;
        g_edi = edi;
        gen();
        if (finished())
            break;
        if (budget && xbox_KeQueryPerformanceCounter() - t0 >= budget)
            break;
    }
}

static int returned_1(void) { return g_eax == 1u; }
static int returned_any(void) { return g_eax != 0u; }

/* State 1: edi/esi the state array and slot, the loader on the stack; 1 when
 * loaded. */
void sub_0006F390(void)
{
    static int64_t last;
    static double due;
    load_steps(sub_0006F390_gen, &last, &due, returned_1);
}

/* State 2: eax the state array, the slot and a flag on the stack; 1 when the
 * stage is set up. */
void sub_00020380(void)
{
    static int64_t last;
    static double due;
    load_steps(sub_00020380_gen, &last, &due, returned_1);
}

/* State 4: ebx the slot, the state array on the stack; 0x65 to play (0x66 to
 * leave) when done. */
void sub_0002C5C0(void)
{
    static int64_t last;
    static double due;
    load_steps(sub_0002C5C0_gen, &last, &due, returned_any);
}

/* ── Precise clock in long sessions (precise_clock; RECOMP_PRECISE_CLOCK) ─
 *
 * The game's clock is whole ms since it started (0x0043E270), and animations ask
 * for it in seconds. Where that is worked out and used on the x87 stack it is
 * exact. Where it is first put in a float it is not: a float holds 24 bits, so
 * past 4.5 hours it moves in steps of 2 ms, past 9 hours 4, past 18 hours 8,
 * and what is drawn from it moves unevenly. The console does the same.
 * The places that do this were found by listing every conversion of the
 * clock to a float. With the option on, each one that is drawn works its
 * difference out again from the clock itself: exact_now() knows the value by
 * its being the clock rounded to a float, and leaves any other alone.
 * Start times kept in memory stay floats. They are read back as stored, so
 * that shifts an animation as a whole by at most half a step, and stays even. */
volatile int g_precise_clock = 1;

#define RECOMP_FLOAT_SUB_HOOK(va)             /* read by recompose's manual_scan.py */
RECOMP_FLOAT_SUB_HOOK(0x0001B16B)
RECOMP_FLOAT_SUB_HOOK(0x0001B382)
RECOMP_FLOAT_SUB_HOOK(0x0001BD49)
RECOMP_FLOAT_SUB_HOOK(0x0001D11C)
RECOMP_FLOAT_SUB_HOOK(0x0001E97B)
RECOMP_FLOAT_SUB_HOOK(0x0001ED2F)
RECOMP_FLOAT_SUB_HOOK(0x00023A7D)
RECOMP_FLOAT_SUB_HOOK(0x00025785)
RECOMP_FLOAT_SUB_HOOK(0x000360E1)
RECOMP_FLOAT_SUB_HOOK(0x00040243)
RECOMP_FLOAT_SUB_HOOK(0x00040A3A)
RECOMP_FLOAT_SUB_HOOK(0x00042C92)
RECOMP_FLOAT_SUB_HOOK(0x00046191)
RECOMP_FLOAT_SUB_HOOK(0x00046230)
RECOMP_FLOAT_SUB_HOOK(0x000464F1)
RECOMP_FLOAT_SUB_HOOK(0x0004AB82)
RECOMP_FLOAT_SUB_HOOK(0x0004C1AE)
RECOMP_FLOAT_SUB_HOOK(0x0004C599)
RECOMP_FLOAT_SUB_HOOK(0x0004C861)
RECOMP_FLOAT_SUB_HOOK(0x000520F5)
RECOMP_FLOAT_SUB_HOOK(0x00052317)
RECOMP_FLOAT_SUB_HOOK(0x000527CB)
RECOMP_FLOAT_SUB_HOOK(0x000528BB)
RECOMP_FLOAT_SUB_HOOK(0x00052B7F)
RECOMP_FLOAT_SUB_HOOK(0x00052C71)
RECOMP_FLOAT_SUB_HOOK(0x00052FBB)
RECOMP_FLOAT_SUB_HOOK(0x000532FD)
RECOMP_FLOAT_SUB_HOOK(0x00053560)
RECOMP_FLOAT_SUB_HOOK(0x0005577B)
RECOMP_FLOAT_SUB_HOOK(0x00056374)
RECOMP_FLOAT_SUB_HOOK(0x00058ABD)
RECOMP_FLOAT_SUB_HOOK(0x00080665)

/* The clock times `scale`, unrounded, if `rounded` is that as a float. */
static int exact_now(float rounded, double scale, double *now)
{
    static const uint32_t clocks[] = { 0x0043E270u };
    uint32_t i;

    for (i = 0; g_precise_clock && i < sizeof clocks / sizeof clocks[0]; i++) {
        *now = XB32(clocks[i]) * scale;
        if ((float)*now == rounded)
            return 1;
    }
    return 0;
}

float recomp_float_sub_hook(uint32_t va, float a, float b)
{
    double now;

    (void)va;
    return exact_now(a, 0.001f, &now) ? (float)(now - b) : a - b;
}

/* sub_00026200 draws a line of text as a wave, its phase 20 radians a second
 * since the game started, in a float: steps of 1/8 radian after a day. It gets
 * the same phase from a time within the last 50 turns instead (to 0.01
 * radian). Nothing it calls reads the clock. */
extern void sub_00026200_gen(void);

void sub_00026200(void)
{
    const double turns_ms = 100.0 * 3.141592653589793 / 0.02;
    uint32_t ms = XB32(0x0043E270u);

    if (g_precise_clock)
        XB32(0x0043E270u) = (uint32_t)(fmod((double)ms, turns_ms) + 0.5);
    sub_00026200_gen();
    XB32(0x0043E270u) = ms;
}

void ddr_judging_install(void)
{
    extern const char *recomp_config_lookup(const char *env_name, const char *key);
    extern void recomp_menu_add_title_option(const char *key, const char *label,
                                             const char *help, volatile int *value);
    const char *v = recomp_config_lookup("RECOMP_INSTANT_JUDGE", "instant_judge");

    g_instant_judge = v && (!strcmp(v, "1") || !strcmp(v, "on"));
    fprintf(stderr, "[DDR] judging %s (instant_judge)\n",
            g_instant_judge ? "at the press" : "as the console does");
    recomp_menu_add_title_option("instant_judge", "Judge steps at the press",
        "Off: the console's judging. The best press before a note counts, so a judgement "
        "shows only once no later press could beat it (a Perfect 33 ms after the note, a "
        "Boo 187 ms after), and pressing again can raise a Good to a Perfect. "
        "On: the first press inside a note's window counts and shows at once, as in "
        "ITGMania and the arcade games. The timing windows are the game's own either way.",
        &g_instant_judge);

    v = recomp_config_lookup("RECOMP_EXACT_TIMING", "exact_timing");
    g_exact_timing = v && (!strcmp(v, "1") || !strcmp(v, "on"));
    fprintf(stderr, "[DDR] step timing %s (exact_timing)\n",
            g_exact_timing ? "exact" : "in whole ticks, as the console does");
    recomp_menu_add_title_option("exact_timing", "Exact step timing",
        "Off: the console's timing. Notes and presses are rounded down to 1/150 s before "
        "they are compared, so where a window ends moves by up to 6.7 ms from one note to "
        "the next, except on tempos that divide 9,000 (150, 180 BPM...). "
        "On: each press is judged from the exact times, against the same windows "
        "(Perfect +-36.7 ms), so they stay put on every note at any tempo. "
        "The demo and presses made before turning it on keep the console's timing.",
        &g_exact_timing);
    hle_dsound_set_pcm_filter(music_eq);
    v = recomp_config_lookup("RECOMP_BOTH_BUTTONS", "both_buttons");
    g_both_buttons = !(v && (!strcmp(v, "0") || !strcmp(v, "off")));
    fprintf(stderr, "[DDR] Double on two controllers: %s (both_buttons)\n",
            g_both_buttons ? "each button of an arrow is a step" : "as the console does");
    recomp_menu_add_title_option("both_buttons", "D-pad and buttons apart in Double",
        "For Double on two controllers, where each arrow is on the D-pad and on a face button "
        "(X left, A down, Y up, B right). Off: the console's way, the two are one arrow, so "
        "with one held, pressing the other does nothing and its note is missed. On: each "
        "press is a step, as it already is in every other mode.",
        &g_both_buttons);
    {
        extern void step_log_install(void);   /* step_log.c: Debug > Save step logs */
        step_log_install();
    }

    {
        extern void recomp_menu_add_preset(const char *name, const char *help,
                                           const char *const *settings);
        extern void recomp_menu_set_welcome(const char *title, const char *text);

        smooth_scroll_on();                  /* read it now, so the menu shows it */
        recomp_menu_add_title_option("smooth_scroll", "Smooth note scrolling",
            "On: the arrows are drawn from the music's exact position, so they move evenly "
            "at 60 Hz and at any higher frame rate. Off: the console's own motion, in steps "
            "of 1/128 of a beat (2 lines of the screen at a time).",
            &g_smooth_scroll);

        clap_once_on();
        recomp_menu_add_title_option("clap_once", "One assist clap per note",
            "On: the Assist clap sounds once for each note, at any frame rate. Off: the "
            "console's own check, which claps again on the next frame for some notes (a third "
            "of them at 60 Hz) and on every frame of a note's 1/150 s tick above 150 Hz, so "
            "claps pile up at high frame rates.",
            &g_clap_once);

        fast_loading_on();
        recomp_menu_add_title_option("fast_loading", "Fast loading",
            "On: a song loads as fast as your PC can read it, so the title card before it "
            "shows only for a moment. Off: the console's pace, about 1.5 s, the same at any "
            "frame rate (before, a higher frame rate loaded faster).",
            &g_fast_loading);

        v = recomp_config_lookup("RECOMP_PRECISE_CLOCK", "precise_clock");
        g_precise_clock = !(v && (!strcmp(v, "0") || !strcmp(v, "off")));
        recomp_menu_add_title_option("precise_clock", "Precise clock in long sessions",
            "On: animations stay even however long the game has been running. Off: the console's "
            "way. It rounds its clock more the longer it runs, to 2 ms after 4.5 hours and 8 ms "
            "after 18, so some menu panels and text move unevenly. No difference in a short session.",
            &g_precise_clock);

        /* The presets (in-game menu, Emulation tab) and the first start's
         * welcome. Original Game: the console as it was, with only the PC's
         * own output lag taken out (audio_sync). Modern PC: everything this
         * port adds. Custom is anything else. */
        static const char *const k_original[] = {
            "frame_cap", "60", "frame_adaptive", "0", "vrr", "0",
            "resolution_scale", "1", "widescreen", "0",
            "smooth_scroll", "0", "instant_judge", "0", "exact_timing", "0", "clap_once", "0",
            "both_buttons", "0", "fast_loading", "0", "precise_clock", "0",
            "low_latency", "0", "audio_sync", "1", NULL
        };
        static const char *const k_modern[] = {
            "frame_cap", "display", "frame_adaptive", "1", "vrr", "1",
            "resolution_scale", "3", "widescreen", "0",
            "smooth_scroll", "1", "instant_judge", "1", "exact_timing", "1", "clap_once", "1",
            "both_buttons", "1", "fast_loading", "1", "precise_clock", "1",
            "low_latency", "1", "audio_sync", "1", NULL
        };
        recomp_menu_add_preset("Original Game",
            "As on the console: 60 Hz with late frames waiting for the next vblank, 640x480, "
            "the arrows in the game's own steps, and the console's judging (the best press "
            "counts, shown once it is final; times in whole 1/150 s).",
            k_original);
        recomp_menu_add_preset("Modern PC",
            "Your display's refresh rate, 3x resolution, smooth arrows, hits judged and shown "
            "the moment you press (as in ITGMania), exact timing, and the lowest input latency.",
            k_modern);
        recomp_menu_set_welcome("Dance Dance Revolution Ultramix",
            "Press Esc or F1 at any time in the game to open this menu: display, frame rate, "
            "controls, sound timing and more. Esc or F1 again closes it.\n\n"
            "Changes to resolution and a few others take effect the next time the game starts.");
    }
}
