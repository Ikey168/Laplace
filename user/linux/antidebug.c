/* What programs do to find a debugger, and what packers need to unpack.
 * tests/qemu/antidebug_gate.py runs it; every line ending in "yes" or a number
 * the gate checks is also what it prints on Linux. */

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/ptrace.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define N 1000

static inline uint64_t tsc(void) {
    uint32_t lo, hi;
    __asm__ volatile("lfence; rdtsc" : "=a"(lo), "=d"(hi));
    return (uint64_t)hi << 32 | lo;
}

static inline void cpuid(void) {
    uint32_t a = 0, b, c = 0, d;
    __asm__ volatile("cpuid" : "+a"(a), "=b"(b), "+c"(c), "=d"(d));
}

static uint64_t ns(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000000u + (uint64_t)t.tv_nsec;
}

static int by_value(const void* a, const void* b) {
    uint64_t x = *(const uint64_t*)a, y = *(const uint64_t*)b;
    return x < y ? -1 : x > y;
}

static uint64_t d[N];

static void report(const char* what) {
    int over = 0;
    for (int i = 0; i < N; i++) over += d[i] > 1000;
    uint64_t first = d[0];
    qsort(d, N, sizeof(d[0]), by_value);
    printf("%s: first %lu, min %lu, median %lu, p99 %lu, max %lu cycles; %d of %d over 1000\n", what, first, d[0],
           d[N / 2], d[N * 99 / 100], d[N - 1], over, N);
}

__attribute__((noinline)) static uint64_t tsc_called(void) { return tsc(); }

static void timing(void) {
    for (int i = 0; i < N; i++) {
        uint64_t t = tsc();
        d[i] = tsc() - t;
    }
    report("rdtsc");
    for (int i = 0; i < N; i++) {
        uint64_t t = tsc();
        cpuid();
        d[i] = tsc() - t;
    }
    report("cpuid");
    for (int i = 0; i < N; i++) {                 /* through a function */
        uint64_t t = tsc_called();
        d[i] = tsc_called() - t;
    }
    report("called");
    uint64_t last = tsc();
    for (int i = 0; i < N; i++) {                 /* from one round of a loop to the next */
        uint64_t t = tsc();
        d[i] = t - last;
        last = t;
    }
    report("loop");
    for (int i = 0; i < N; i++) {
        uint64_t t = tsc();
        syscall(SYS_getppid);
        d[i] = tsc() - t;
    }
    report("getppid");
    /* After so many reads that a debugger might give up hiding: */
    for (int i = 0; i < 70000; i++) tsc();
    for (int i = 0; i < N; i++) {
        uint64_t t = tsc();
        d[i] = tsc() - t;
    }
    report("late");
    /* Real work takes its time. */
    uint64_t n0 = ns(), t0 = tsc();
    volatile uint32_t x = 1;
    for (int i = 0; i < 3000000; i++) x = x * 3 + 1;
    uint64_t c = tsc() - t0, n = ns() - n0;
    printf("work: 3 million rounds took %lu thousand cycles, %lu us: at least a cycle each %s\n", c / 1000, n / 1000,
           c > 3000000 ? "yes" : "NO");
}

/* The counter's rate against the clock, asleep and while reading it hard. */
static double rate(int spin) {
    uint64_t n0 = ns(), t0 = tsc(), n1;
    if (spin) {
        do { for (int i = 0; i < 100; i++) tsc(); } while ((n1 = ns()) - n0 < 50000000);
    } else {
        usleep(50000);
        n1 = ns();
    }
    return (double)(tsc() - t0) / (double)(n1 - n0);
}

static int tracer(void) {
    char b[4096], *t;
    int fd = open("/proc/self/status", O_RDONLY);
    ssize_t n = fd < 0 ? -1 : read(fd, b, sizeof(b) - 1);
    close(fd);
    if (n <= 0) return -1;
    b[n] = 0;
    t = strstr(b, "\nTracerPid:\t");
    return t ? atoi(t + 12) : -1;
}

static const char* yes(int ok) { return ok ? "yes" : "NO"; }

static int traceme(void) { return ptrace(PTRACE_TRACEME, 0, 0, 0) == 0 ? 0 : errno; }

static void tracing(void) {
    fflush(stdout);
    pid_t c = fork();
    if (c == 0) {
        int before = tracer(), first = traceme(), during = tracer(), again = traceme();
        int bad = (before != 0) | (first != 0) << 1 | (during != getppid()) << 2 | (again != EPERM) << 3;
        pid_t g = fork();
        if (g == 0) _exit((tracer() != 0) | (traceme() != 0) << 1);
        int st = 0;
        waitpid(g, &st, 0);
        _exit(bad | WEXITSTATUS(st) << 4);
    }
    int st = 0;
    /* Its tracer now: on Linux it stops for its child's SIGCHLD. */
    while (waitpid(c, &st, 0) == c && WIFSTOPPED(st)) ptrace(PTRACE_CONT, c, 0, 0);
    int b = WIFEXITED(st) ? WEXITSTATUS(st) : 255;
    printf("ptrace: untraced at first %s, TRACEME works %s, TracerPid is then the parent %s, "
           "a second TRACEME is EPERM %s, a child starts untraced %s\n",
           yes(!(b & 1)), yes(!(b & 2)), yes(!(b & 4)), yes(!(b & 8)), yes(!(b >> 4)));
    errno = 0;
    long r = ptrace(PTRACE_ATTACH, 99999999, 0, 0);
    printf("ptrace: attaching to no one is ESRCH %s\n", yes(r == -1 && errno == ESRCH));
}

static void proc(void) {
    char b[512], line[512];
    ssize_t n = readlink("/proc/self/exe", b, sizeof(b) - 1);
    b[n > 0 ? n : 0] = 0;
    const char* base = strrchr(b, '/');
    int code = 0, stack = 0;
    FILE* f = fopen("/proc/self/maps", "r");
    while (f && fgets(line, sizeof(line), f)) {
        unsigned long lo, hi;
        char prot[8];
        if (sscanf(line, "%lx-%lx %7s", &lo, &hi, prot) != 3) continue;
        if ((unsigned long)&proc >= lo && (unsigned long)&proc < hi) code = prot[2] == 'x';
        if ((unsigned long)b >= lo && (unsigned long)b < hi) stack = strstr(line, "[stack]") != 0;
    }
    if (f) fclose(f);
    char own[32];
    snprintf(own, sizeof(own), "/proc/%d/comm", getpid());
    f = fopen(own, "r");
    int comm = f && fgets(line, sizeof(line), f) && base && !strncmp(line, base + 1, strcspn(line, "\n"));
    if (f) fclose(f);
    printf("proc: exe names the program %s, comm too %s, maps has this code %s and the stack %s\n",
           yes(base && strstr(base, "antidebug")), yes(comm), yes(code), yes(stack));
}

/* Unpack code through a shared mapping of a memfd, as UPX does: the last
 * instructions lie past the end of the file, in its last page. */
static void unpack(void) {
    static const unsigned char code[] = { 0xb8, 42, 0, 0, 0, 0xc3 };   /* mov $42, %eax; ret */
    int fd = memfd_create("packed", MFD_CLOEXEC);
    int sized = fd >= 0 && ftruncate(fd, 4096 + 3) == 0;
    unsigned char* w = mmap(0, 8192, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (!sized || w == MAP_FAILED) {
        printf("memfd: no shared mapping (%s)\n", strerror(errno));
        return;
    }
    char b[16] = { 0 };
    memcpy(w, "stored", 6);
    int rd = pread(fd, b, 6, 0) == 6 && !memcmp(b, "stored", 6);
    int wr = pwrite(fd, "WRITE", 5, 100) == 5 && !memcmp(w + 100, "WRITE", 5) && !memcmp(w, "stored", 6);
    memcpy(w + 4096, code, sizeof(code));
    msync(w, 8192, MS_SYNC);
    munmap(w, 8192);
    int size = lseek(fd, 0, SEEK_END) == 4096 + 3;
    unsigned char* x = mmap(0, 8192, PROT_READ | PROT_EXEC, MAP_SHARED, fd, 0);
    close(fd);
    int ran = x != MAP_FAILED && !memcmp(x + 4096, code, sizeof(code)) ? ((int (*)(void))(uintptr_t)(x + 4096))() : -1;
    printf("memfd: read sees a store %s, the mapping sees a write %s, the size stays %s, "
           "code past the end of the file ran %s\n", yes(rd), yes(wr), yes(size), yes(ran == 42));
}

/* Does the CPU say it is virtual? */
static void identity(void) {
    uint32_t r[4], t[13];
    char cpu[49] = "";
    __asm__ volatile("cpuid" : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3]) : "a"(1), "c"(0));
    int bit = r[2] >> 31;
    __asm__ volatile("cpuid" : "=a"(t[0]), "=b"(t[1]), "=c"(t[2]), "=d"(t[3]) : "a"(0x40000000), "c"(0));
    t[4] = 0;
    for (uint32_t i = 0; i < 3; i++) {
        __asm__ volatile("cpuid" : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3]) : "a"(0x80000002 + i), "c"(0));
        memcpy(cpu + 16 * i, r, 16);
    }
    const char* v = (const char*)&t[1];
    int named = strstr(v, "TCG") || strstr(v, "KVM") || strstr(v, "Micro") || strstr(v, "VMware") || strstr(cpu, "QEMU") || strstr(cpu, "KVM");
    printf("identity: \"%s\", no hypervisor bit %s, no hypervisor's name %s\n", cpu, yes(!bit), yes(!named));
}

int main(void) {
    identity();
    timing();
    double idle = rate(0), busy = rate(1);
    printf("clock: the counter runs at %.2f GHz asleep, %.2f GHz read in a loop: the same %s\n", idle, busy,
           yes(busy > idle * 0.95 && busy < idle * 1.05));
    uint64_t t0 = tsc(), want = (uint64_t)(idle * 20e6), reads = 0;
    while (tsc() - t0 < want) reads++;
    printf("wait: a 20 ms wait on the counter ended %s\n", yes(reads > 0));
    tracing();
    proc();
    unpack();
    return 0;
}
