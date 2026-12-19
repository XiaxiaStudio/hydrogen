// icount.c - run a child process and report its user-space hardware
// instruction and CPU-cycle counts via perf_event_open(2).
//
// Build:  gcc -O2 tests/tools/perf_probe/icount.c -o /tmp/icount
// Usage:  /tmp/icount /path/to/program [args...]
//
// The child's stdout/stderr are inherited unchanged; the counters are printed
// to stderr after the child exits.  This works without the `perf` tool and
// without root as long as kernel.perf_event_paranoid <= 2 (user-space
// counting of one's own child is allowed).
//
// Note: instructions/cycles count the whole process (startup included), so
// they are only meaningful when compared between programs doing the same
// work.  For H native binaries startup is tiny (~1-2K instructions); for the
// C++ reference binaries it includes libc/stdio startup (~1M instructions).
#define _GNU_SOURCE
#include <errno.h>
#include <linux/perf_event.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

static long perf_open(struct perf_event_attr *attr, pid_t pid) {
    return syscall(__NR_perf_event_open, attr, pid, -1, -1, 0);
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s program [args...]\n", argv[0]);
        return 2;
    }
    int p[2];
    if (pipe(p) != 0) {
        perror("pipe");
        return 2;
    }
    pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        return 2;
    }
    if (pid == 0) {
        char c;
        close(p[1]);
        /* Wait until the parent has opened the counters on us. */
        if (read(p[0], &c, 1) != 1) _exit(126);
        close(p[0]);
        execv(argv[1], argv + 1);
        perror("execv");
        _exit(127);
    }
    close(p[0]);

    struct perf_event_attr attr;
    memset(&attr, 0, sizeof(attr));
    attr.type = PERF_TYPE_HARDWARE;
    attr.size = sizeof(attr);
    attr.disabled = 0;
    attr.exclude_kernel = 1;
    attr.exclude_hv = 1;

    attr.config = PERF_COUNT_HW_INSTRUCTIONS;
    long fd_instr = perf_open(&attr, pid);
    attr.config = PERF_COUNT_HW_CPU_CYCLES;
    long fd_cyc = perf_open(&attr, pid);
    if (fd_instr < 0 || fd_cyc < 0) {
        fprintf(stderr, "icount: perf_event_open failed: %s "
                        "(need perf_event_paranoid <= 2)\n", strerror(errno));
        kill(pid, SIGKILL);
        waitpid(pid, NULL, 0);
        return 3;
    }

    char go = 'x';
    if (write(p[1], &go, 1) != 1) { /* ignore */ }
    close(p[1]);

    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) { /* retry */ }

    unsigned long long instr = 0, cycles = 0;
    if (read(fd_instr, &instr, sizeof(instr)) != sizeof(instr)) instr = 0;
    if (read(fd_cyc, &cycles, sizeof(cycles)) != sizeof(cycles)) cycles = 0;
    fprintf(stderr, "instr=%llu cycles=%llu\n", instr, cycles);
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return 1;
}
