/* The vDSO: the shared library Linux maps into every program, so that reading a
 * clock need not enter the kernel. Laplace's enters it: every clock a program
 * reads must be recorded. It is here because programs expect one, at
 * AT_SYSINFO_EHDR and in /proc/self/maps. The names, versions, and layout are
 * Linux 6.1's. */

typedef long word;

static inline word call2(word nr, word a, word b) {
    word r;
    __asm__ volatile("syscall" : "=a"(r) : "a"(nr), "D"(a), "S"(b) : "rcx", "r11", "memory");
    return r;
}

#define EXPORT(name) __attribute__((weak, alias("__vdso_" #name)))

int __vdso_clock_gettime(int clock, void* ts) { return (int)call2(228, clock, (word)ts); }
int __vdso_gettimeofday(void* tv, void* tz) { return (int)call2(96, (word)tv, (word)tz); }
int __vdso_clock_getres(int clock, void* ts) { return (int)call2(229, clock, (word)ts); }
word __vdso_time(word* t) { return call2(201, (word)t, 0); }

/* One CPU, one node. */
word __vdso_getcpu(unsigned* cpu, unsigned* node, void* unused) {
    (void)unused;
    if (cpu) *cpu = 0;
    if (node) *node = 0;
    return 0;
}

int clock_gettime(int clock, void* ts) EXPORT(clock_gettime);
int gettimeofday(void* tv, void* tz) EXPORT(gettimeofday);
int clock_getres(int clock, void* ts) EXPORT(clock_getres);
word time(word* t) EXPORT(time);
word getcpu(unsigned* cpu, unsigned* node, void* unused) EXPORT(getcpu);
