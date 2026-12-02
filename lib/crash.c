/* crash.c: when a slynx program crashes, a few lines in ~/.local/state/slynx/crash.log
 *
 * (slynxsys went away while she typed elsewhere, and nothing told why.)
 * On SIGSEGV, SIGBUS, SIGFPE, SIGILL or SIGABRT: the (local) time, the program, its pid, the signal and
 * the call stack (glibc's backtrace) are added to the file, then the program dies as it would
 * have anyway (the signal again, default action: a core file if those are on).
 * Costs nothing while the program runs: it only does something when it crashes.
 *
 * In the stack, "slynxsys(+0x1a2b3)" is an offset in the program; the line it came from:
 *   addr2line -f -C -e /usr/local/bin/slynxsys 0x1a2b3
 * Only functions safe inside a signal handler are used there (write, open, backtrace_symbols_fd);
 * the file's name is put together beforehand. */
#define _GNU_SOURCE
#include <errno.h>
#include <execinfo.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "slynx.h"

#define CRASH_MAX_BYTES (1024 * 1024)   /* bigger than this at start: moved to crash.log.old */

static char crash_path[4096];
static long utc_offset;                 /* seconds east of UTC, from sx_crash_log (localtime isn't safe in the handler) */
static char alt_stack[64 * 1024];       /* a stack overflow still gets its lines written */
static const int SIGNALS[] = { SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT };

static void put(int fd, const char *s)
{
    size_t n = strlen(s);
    while (n) {
        ssize_t w = write(fd, s, n);
        if (w < 0 && errno == EINTR)
            continue;
        if (w <= 0)
            return;
        s += w;
        n -= (size_t) w;
    }
}

static void put_num(int fd, long long v, int width)    /* zero-padded to `width` digits */
{
    char b[24];
    int i = sizeof b;
    b[--i] = 0;
    int neg = v < 0;
    unsigned long long u = neg ? -(unsigned long long) v : (unsigned long long) v;
    do {
        b[--i] = '0' + u % 10;
        u /= 10;
        width--;
    } while (u && i > 1);
    while (width-- > 0 && i > 1)
        b[--i] = '0';
    if (neg && i > 0)
        b[--i] = '-';
    put(fd, b + i);
}

static const char *sig_name(int sig)
{
    switch (sig) {
    case SIGSEGV: return "SIGSEGV (bad memory access)";
    case SIGBUS:  return "SIGBUS (bad memory access)";
    case SIGFPE:  return "SIGFPE (arithmetic: division by zero)";
    case SIGILL:  return "SIGILL (illegal instruction)";
    case SIGABRT: return "SIGABRT (abort: a failed check)";
    }
    return "signal";
}

static void on_crash(int sig, siginfo_t *si, void *ctx)
{
    (void) ctx;
    int fd = open(crash_path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
    if (fd >= 0) {
        /* local time, with the offset taken at start: localtime isn't safe here */
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        long long t = ts.tv_sec + utc_offset, days = t / 86400, secs = t % 86400;
        /* days since 1970 → year-month-day (Howard Hinnant's civil_from_days) */
        long long z = days + 719468, era = z / 146097, doe = z - era * 146097;
        long long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
        long long y = yoe + era * 400, doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
        long long mp = (5 * doy + 2) / 153, d = doy - (153 * mp + 2) / 5 + 1;
        long long mo = mp < 10 ? mp + 3 : mp - 9;
        if (mo <= 2)
            y++;
        put(fd, "\n=== ");
        put_num(fd, y, 4); put(fd, "-"); put_num(fd, mo, 2); put(fd, "-"); put_num(fd, d, 2);
        put(fd, " "); put_num(fd, secs / 3600, 2); put(fd, ":"); put_num(fd, secs / 60 % 60, 2);
        put(fd, ":"); put_num(fd, secs % 60, 2); put(fd, "  ");
        put(fd, program_invocation_short_name);
        put(fd, " (pid "); put_num(fd, getpid(), 0); put(fd, "): ");
        put(fd, sig_name(sig));
        if (si->si_code == SI_USER || si->si_code == SI_TKILL) {     /* sent, not a fault of ours */
            put(fd, ", sent by pid ");
            put_num(fd, si->si_pid, 0);
        } else if (sig == SIGSEGV || sig == SIGBUS) {
            put(fd, " at 0x");
            char hex[2 * sizeof(void *) + 1];
            unsigned long a = (unsigned long) si->si_addr;
            for (int i = (int) sizeof hex - 2; i >= 0; i--, a >>= 4)
                hex[i] = "0123456789abcdef"[a & 15];
            hex[sizeof hex - 1] = 0;
            put(fd, hex);
        }
        put(fd, "\n");
        void *frames[64];
        int n = backtrace(frames, 64);
        backtrace_symbols_fd(frames, n, fd);
        close(fd);
    }
    /* SA_RESETHAND put the default back: the same signal again ends the program for real */
    raise(sig);
}

void sx_crash_log(void)
{
    static int done;
    if (done)
        return;
    done = 1;

    const char *state = getenv("XDG_STATE_HOME"), *home = getenv("HOME");
    char dir[4096];
    if (state && *state == '/')
        snprintf(dir, sizeof dir, "%s/slynx", state);
    else if (home && *home)
        snprintf(dir, sizeof dir, "%s/.local/state/slynx", home);
    else
        return;
    if (snprintf(crash_path, sizeof crash_path, "%s/crash.log", dir) >= (int) sizeof crash_path) {
        crash_path[0] = 0;
        return;
    }
    sx_mkdirs(dir, 0700);

    struct stat st;
    if (stat(crash_path, &st) == 0 && st.st_size > CRASH_MAX_BYTES) {
        char old[4096 + 8];
        snprintf(old, sizeof old, "%s.old", crash_path);
        rename(crash_path, old);
    }

    time_t now = time(NULL);
    struct tm lt;
    if (localtime_r(&now, &lt))
        utc_offset = lt.tm_gmtoff;

    /* backtrace's first call loads libgcc: done now, not inside the handler */
    void *warm[1];
    backtrace(warm, 1);

    stack_t ss = { .ss_sp = alt_stack, .ss_size = sizeof alt_stack, .ss_flags = 0 };
    sigaltstack(&ss, NULL);

    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_sigaction = on_crash;
    sa.sa_flags = SA_SIGINFO | SA_RESETHAND | SA_ONSTACK;
    sigemptyset(&sa.sa_mask);
    for (size_t i = 0; i < sizeof SIGNALS / sizeof SIGNALS[0]; i++)
        sigaction(SIGNALS[i], &sa, NULL);
}
