/* What loaders, droppers, and protectors do to each other and to themselves:
 * run programs that were never in the filesystem image, share memory between
 * processes, and trace. tests/qemu/loaders_gate.py runs it. Every check prints
 * "yes" on Linux too. */

#define _GNU_SOURCE
#include <dirent.h>
#include <elf.h>
#include <errno.h>
#include <fcntl.h>
#include <setjmp.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/auxv.h>
#include <sys/mman.h>
#include <sys/personality.h>
#include <sys/ptrace.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/uio.h>
#include <sys/user.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define FUTEX_WAIT 0
#define FUTEX_WAKE 1
#ifndef BUS_ADRERR
#define BUS_ADRERR 2
#endif

static void check(const char* what, int ok) {
    printf("%s: %s\n", what, ok ? "yes" : "NO");
    fflush(stdout);
}

static int slurp(const char* path, char* b, size_t cap) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    size_t n = 0;
    ssize_t r;
    while (n < cap - 1 && (r = read(fd, b + n, cap - 1 - n)) > 0) n += (size_t)r;
    close(fd);
    b[n] = 0;
    return (int)n;
}

static int copy_self(int to) {
    static char b[65536];
    int from = open("/proc/self/exe", O_RDONLY);
    ssize_t n;
    if (from < 0) return 0;
    while ((n = read(from, b, sizeof(b))) > 0) if (write(to, b, (size_t)n) != n) return 0;
    close(from);
    return n == 0;
}

static int status_of(pid_t c) {
    int st = -1;
    return waitpid(c, &st, 0) == c && WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

/* ---- Running programs made here ---- */

/* The second stage: is it what it should be? Exits with a bit per failure. */
static int stage(int argc, char** argv) {
    char exe[300] = "", b[4096];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n > 0) exe[n] = 0;
    int bad = 0;
    if (!strstr(exe, argv[2])) bad |= 1;
    if (argc < 4 || strcmp(argv[3], "an argument") || !getenv("STAGE") || strcmp(getenv("STAGE"), "two")) bad |= 2;
    int len = slurp("/proc/self/cmdline", b, sizeof(b));
    if (len < 10 || memcmp(b, argv[0], strlen(argv[0]) + 1) || !memmem(b, (size_t)len, "an argument", 12)) bad |= 4;
    len = slurp("/proc/self/environ", b, sizeof(b));
    if (len < 9 || !memmem(b, (size_t)len, "STAGE=two", 10)) bad |= 8;
    int fd = open("/proc/self/exe", O_RDONLY);                /* it can read itself, with a name or without */
    if (fd < 0 || read(fd, b, 4) != 4 || memcmp(b, "\177ELF", 4)) bad |= 16;
    if (bad) fprintf(stderr, "stage two: %s: %x\n", exe, bad);
    return bad;
}

static pid_t run(const char* path, int fd, const char* expect) {
    char* av[] = { "stage", "two", (char*)expect, "an argument", 0 };
    char* ev[] = { "STAGE=two", 0 };
    fflush(stdout);
    pid_t c = fork();
    if (c) return c;
    if (path) execve(path, av, ev);
    else syscall(SYS_execveat, fd, "", av, ev, AT_EMPTY_PATH);
    _exit(100 + errno);
}

static void programs(void) {
    char path[64];
    mkdir("/tmp/laplace-loaders", 0755);
    if (chdir("/tmp/laplace-loaders")) return check("exec: a working directory", 0);
    int fd = open("dropped", O_RDWR | O_CREAT | O_TRUNC, 0644);
    check("exec: a program copied itself", copy_self(fd));
    check("exec: not while it is open for writing, nor without an execute bit",
          status_of(run("./dropped", 0, "x")) == 100 + EACCES && fchmod(fd, 0755) == 0 &&
          status_of(run("./dropped", 0, "x")) == 100 + ETXTBSY);
    close(fd);
    check("exec: the copy runs", status_of(run("./dropped", 0, "/tmp/laplace-loaders/dropped")) == 0);

    /* It deletes itself while it runs. */
    int hold[2];
    char b[300];
    if (pipe(hold)) return;
    pid_t c = fork();
    if (c == 0) {
        close(hold[1]);
        dup2(hold[0], 0);
        char* av[] = { "dropped", "wait", 0 };
        execv("./dropped", av);
        _exit(1);
    }
    close(hold[0]);
    snprintf(path, sizeof(path), "/proc/%d/comm", c);
    for (int i = 0; i < 1000 && (slurp(path, b, sizeof(b)) < 0 || strcmp(b, "dropped\n")); i++) usleep(1000);
    int wr = open("dropped", O_WRONLY);
    int busy = wr < 0 && errno == ETXTBSY;
    unlink("dropped");
    snprintf(path, sizeof(path), "/proc/%d/exe", c);
    ssize_t n = readlink(path, b, sizeof(b) - 1);
    b[n > 0 ? n : 0] = 0;
    int gone = !strcmp(b, "/tmp/laplace-loaders/dropped (deleted)");
    fd = open(path, O_RDONLY);
    struct stat st;
    int back = fd >= 0 && fstat(fd, &st) == 0 && st.st_size > 10000 && pread(fd, b, 4, 0) == 4 && !memcmp(b, "\177ELF", 4);
    close(fd);
    check("exec: a running program is not written, and when deleted is still at /proc/PID/exe", busy && gone && back);
    close(hold[1]);
    check("exec: and it ends as it would have", status_of(c) == 7);

    fd = memfd_create("payload", 0);
    check("memfd: a program copied into one", fd >= 0 && copy_self(fd));
    snprintf(path, sizeof(path), "/proc/self/fd/%d", fd);
    n = readlink(path, b, sizeof(b) - 1);
    b[n > 0 ? n : 0] = 0;
    check("memfd: its link names it", !strcmp(b, "/memfd:payload (deleted)"));
    check("memfd: runs by /proc/self/fd", status_of(run(path, 0, "/memfd:payload (deleted)")) == 0);
    check("memfd: runs by its descriptor", status_of(run(0, fd, "/memfd:payload (deleted)")) == 0);
    close(fd);

    fd = open("script", O_RDWR | O_CREAT | O_TRUNC, 0755);
    dprintf(fd, "#! %s/interp  script-arg \nnot a program\n", "/tmp/laplace-loaders");
    close(fd);
    fd = open("interp", O_RDWR | O_CREAT | O_TRUNC, 0755);
    copy_self(fd);
    close(fd);
    c = fork();
    if (c == 0) {
        execl("./script", "replaced", "tail", (char*)0);
        _exit(1);
    }
    check("exec: a script runs its interpreter", status_of(c) == 9);
    fd = open("junk", O_RDWR | O_CREAT | O_TRUNC, 0755);
    check("exec: what is not a program is refused", write(fd, "\177ELF and no more", 16) == 16 && close(fd) == 0 &&
          status_of(run("./junk", 0, "x")) == 100 + ENOEXEC);
    unlink("script"); unlink("interp"); unlink("junk");
    if (chdir("/") == 0) rmdir("/tmp/laplace-loaders");
}

/* ---- Shared memory ---- */

static long futex(uint32_t* u, int op, uint32_t v) { return syscall(SYS_futex, u, op, v, 0, 0, 0); }

static sigjmp_buf g_back;
static volatile int g_sig, g_code;
static void on_sig(int s, siginfo_t* si, void* uc) {
    (void)uc;
    g_sig = s;
    g_code = si->si_code;
    siglongjmp(g_back, 1);
}

static uint32_t* volatile g_talk;         /* the gate asks who wrote g_talk[1] */

__attribute__((noinline)) static void answer(uint32_t* m) { m[1] = m[2000] + 1; }

static void shared(void) {
    uint32_t* m = mmap(0, 8192, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    g_talk = m;
    fflush(stdout);
    pid_t c = fork();
    if (c == 0) {
        while (__atomic_load_n(&m[0], __ATOMIC_ACQUIRE) == 0) futex(&m[0], FUTEX_WAIT, 0);
        answer(m);
        __atomic_store_n(&m[0], 2, __ATOMIC_RELEASE);
        futex(&m[0], FUTEX_WAKE, 1);
        _exit(0);
    }
    usleep(20000);
    m[2000] = 41;
    __atomic_store_n(&m[0], 1, __ATOMIC_RELEASE);
    futex(&m[0], FUTEX_WAKE, 1);
    uint32_t v;
    while ((v = __atomic_load_n(&m[0], __ATOMIC_ACQUIRE)) != 2) futex(&m[0], FUTEX_WAIT, v);
    check("shared: parent and child talk through anonymous memory and futexes", m[1] == 42 && status_of(c) == 0);

    int fd = memfd_create("both", 0);
    if (ftruncate(fd, 4096)) return;
    unsigned char* w = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    unsigned char* x = mmap(0, 4096, PROT_READ | PROT_EXEC, MAP_SHARED, fd, 0);
    static const unsigned char code[] = { 0xb8, 1, 0, 0, 0, 0xc3 };
    memcpy(w, code, sizeof(code));
    int sum = 0;
    for (int i = 0; i < 100; i++) {                           /* no system call between a store and its run */
        w[1] = (unsigned char)i;
        __asm__ volatile("cpuid" : : "a"(0), "c"(0) : "rbx", "rdx", "memory");
        sum += ((int (*)(void))(uintptr_t)x)();
    }
    check("shared: code written through one mapping runs through another", sum == 4950);
    close(fd);
    c = fork();
    if (c == 0) {
        w[1] = 77;
        _exit(0);
    }
    check("shared: another process changes it", status_of(c) == 0 && ((int (*)(void))(uintptr_t)x)() == 77);

    fd = open("/tmp/laplace-shared", O_RDWR | O_CREAT | O_TRUNC, 0600);
    if (write(fd, "file", 4) != 4) return;
    char* f = mmap(0, 8192, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    memcpy(f, "FI", 2);
    char b[8] = "";
    int named = pread(fd, b, 4, 0) == 4 && !memcmp(b, "FIle", 4) && pwrite(fd, "LE", 2, 2) == 2 && !memcmp(f, "FILE", 4);
    f = mremap(f, 8192, 1 << 20, MREMAP_MAYMOVE);
    check("shared: a named file and its mapping are one, moved or not", named && f != MAP_FAILED && !memcmp(f, "FILE", 4));
    struct sigaction sa = { .sa_sigaction = on_sig, .sa_flags = SA_SIGINFO }, old;
    sigaction(SIGBUS, &sa, &old);
    g_sig = 0;
    if (!sigsetjmp(g_back, 1)) ((volatile char*)f)[4096] = 1;
    sigaction(SIGBUS, &old, 0);
    check("shared: past the end of the file is SIGBUS", g_sig == SIGBUS && g_code == BUS_ADRERR);
    close(fd);
    unlink("/tmp/laplace-shared");
}

/* ---- Tracing ---- */

static volatile long g_secret = 0x1111;
static volatile int g_stay = 1;

__attribute__((noinline)) static long nanomite(long x) {
    __asm__ volatile("int3; add $1, %0" : "+a"(x));            /* the tracer puts in what int3 replaced */
    return x;
}

static int stopped(pid_t c, int* st) { return waitpid(c, st, 0) == c && WIFSTOPPED(*st); }

static void tracing(void) {
    int st = 0;
    struct user_regs_struct r;
    fflush(stdout);
    pid_t c = fork();
    if (c == 0) {
        ptrace(PTRACE_TRACEME, 0, 0, 0);
        raise(SIGSTOP);
        long v = nanomite(5);
        errno = 0;
        long p = syscall(SYS_getppid);
        _exit(v == 106 && p == 4242 ? 3 : 4);
    }
    int ok = stopped(c, &st) && WSTOPSIG(st) == SIGSTOP;
    ptrace(PTRACE_SETOPTIONS, c, 0, PTRACE_O_TRACESYSGOOD | PTRACE_O_TRACEEXIT | PTRACE_O_EXITKILL);
    ptrace(PTRACE_CONT, c, 0, 0);
    siginfo_t si;
    ok = ok && stopped(c, &st) && WSTOPSIG(st) == SIGTRAP && ptrace(PTRACE_GETSIGINFO, c, 0, &si) == 0 && si.si_signo == SIGTRAP;
    check("ptrace: a child stops, and at its int3", ok);
    ptrace(PTRACE_GETREGS, c, 0, &r);
    unsigned char at = (unsigned char)ptrace(PTRACE_PEEKTEXT, c, r.rip - 1, 0);
    ok = r.rax == 5;
    r.rax += 100;
    ptrace(PTRACE_SETREGS, c, 0, &r);
    int steps = 0;
    unsigned long long from = r.rip;
    while (steps < 3 && ptrace(PTRACE_SINGLESTEP, c, 0, 0) == 0 && stopped(c, &st) && WSTOPSIG(st) == SIGTRAP) {
        ptrace(PTRACE_GETREGS, c, 0, &r);
        if (!steps) ok = ok && r.rip > from && r.rip <= from + 7;
        steps++;
    }
    check("ptrace: the parent supplies what int3 replaced, and steps", at == 0xCC && steps == 3 && ok);
    int calls = 0, forged = 0, in = 0;
    while (ptrace(PTRACE_SYSCALL, c, 0, 0) == 0 && stopped(c, &st)) {
        if (st >> 8 == (SIGTRAP | PTRACE_EVENT_EXIT << 8)) break;
        if (WSTOPSIG(st) != (SIGTRAP | 0x80)) continue;
        calls++;
        in = !in;
        ptrace(PTRACE_GETREGS, c, 0, &r);
        if (r.orig_rax != SYS_getppid) continue;
        if (in && (long)r.rax == -ENOSYS) forged |= 1;
        if (!in && (long)r.rax == getpid()) {
            ptrace(PTRACE_POKEUSER, c, offsetof(struct user_regs_struct, rax), 4242);
            forged |= 2;
        }
    }
    unsigned long msg = 0;
    ptrace(PTRACE_GETEVENTMSG, c, 0, &msg);
    ptrace(PTRACE_CONT, c, 0, 0);
    check("ptrace: system calls stop before and after, and the result can be changed",
          calls >= 2 && forged == 3 && msg >> 8 == 3 && status_of(c) == 3);

    /* Someone else's process. */
    int pfd[2], go[2];
    if (pipe(pfd) || pipe(go)) return;
    c = fork();
    if (c == 0) {
        char b;
        if (write(pfd[1], "r", 1) != 1) _exit(1);
        if (read(go[0], &b, 1) != 1) _exit(2);                /* blocked here when it is attached to */
        while (g_stay) getppid();
        _exit(b == 'g' ? (int)(g_secret & 0x7F) : 5);
    }
    char b[256];
    if (read(pfd[0], b, 1) != 1) return;
    usleep(20000);
    ok = ptrace(PTRACE_ATTACH, c, 0, 0) == 0 && stopped(c, &st) && WSTOPSIG(st) == SIGSTOP;
    snprintf(b, sizeof(b), "/proc/%d/status", c);
    static char s[8192];
    slurp(b, s, sizeof(s));
    char* t = strstr(s, "TracerPid:\t");
    check("ptrace: attach, and the target's status says so", ok && t && atoi(t + 11) == getpid() && strstr(s, "State:\tt"));
    errno = 0;
    long sec = ptrace(PTRACE_PEEKDATA, c, &g_secret, 0);
    ok = sec == 0x1111 && ptrace(PTRACE_POKEDATA, c, &g_secret, 0x2222L) == 0;
    ptrace(PTRACE_DETACH, c, 0, 0);
    long val = 0x3344;
    struct iovec l = { &sec, 8 }, rv = { (void*)&g_secret, 8 };
    ok = ok && process_vm_readv(c, &l, 1, &rv, 1, 0) == 8 && sec == 0x2222;
    l.iov_base = &val;
    ok = ok && process_vm_writev(c, &l, 1, &rv, 1, 0) == 8;
    snprintf(b, sizeof(b), "/proc/%d/mem", c);
    int mem = open(b, O_RDWR), zero = 0;
    if (write(go[1], "g", 1) != 1) return;
    ok = ok && pread(mem, &sec, 8, (off_t)(uintptr_t)&g_secret) == 8 && sec == 0x3344 &&
         pwrite(mem, &zero, 4, (off_t)(uintptr_t)&g_stay) == 4;
    close(mem);
    check("ptrace: its memory, traced or not; its interrupted read goes on", ok && status_of(c) == 0x44);

    /* A program started under a tracer stops at its first instruction. */
    c = fork();
    if (c == 0) {
        ptrace(PTRACE_TRACEME, 0, 0, 0);
        execl("/proc/self/exe", "loaders", "seven", (char*)0);
        _exit(1);
    }
    ok = stopped(c, &st) && WSTOPSIG(st) == SIGTRAP;
    ptrace(PTRACE_SETOPTIONS, c, 0, PTRACE_O_TRACEFORK);
    ptrace(PTRACE_CONT, c, 0, 0);
    ok = ok && stopped(c, &st) && st >> 8 == (SIGTRAP | PTRACE_EVENT_FORK << 8);
    ptrace(PTRACE_GETEVENTMSG, c, 0, &msg);
    ok = ok && waitpid((pid_t)msg, &st, __WALL) == (pid_t)msg && WIFSTOPPED(st);
    ptrace(PTRACE_DETACH, (pid_t)msg, 0, 0);
    while (ptrace(PTRACE_CONT, c, 0, 0) == 0 && stopped(c, &st)) { }
    check("ptrace: execve and fork stop, and the new child is traced", ok && WIFEXITED(st) && WEXITSTATUS(st) == 7);
}

/* ---- Traps a program sets for a debugger ---- */

static volatile int g_traps;
static void on_trap(int s, siginfo_t* si, void* uc) {
    (void)s;
    (void)si;
    ((ucontext_t*)uc)->uc_mcontext.gregs[17 /* REG_EFL */] &= ~0x100L;
    g_traps++;
}

static void off_the_map(int s, siginfo_t* si, void* uc) {
    (void)s;
    (void)si;
    ((ucontext_t*)uc)->uc_mcontext.gregs[16 /* REG_RIP */] = (long long)0x8000000000000000ULL;
}

static void traps(void) {
    struct sigaction sa = { .sa_sigaction = on_trap, .sa_flags = SA_SIGINFO }, old;
    sigaction(SIGTRAP, &sa, &old);
    int seen[3];
    g_traps = 0;
    for (int i = 0; i < 2000; i++) {
        __asm__ volatile("lea -128(%%rsp), %%rsp; pushfq; orq $0x100, (%%rsp); popfq; nop; nop; lea 128(%%rsp), %%rsp" : : : "cc", "memory");
    }
    seen[0] = g_traps;
    __asm__ volatile(".byte 0xf1");
    seen[1] = g_traps;
    __asm__ volatile("int3");
    seen[2] = g_traps;
    sigaction(SIGTRAP, &old, 0);
    check("traps: the trap flag, int1, and int3 reach the program's handler", seen[0] == 2000 && seen[1] == 2001 && seen[2] == 2002);
    struct sigaction lost = { .sa_sigaction = off_the_map, .sa_flags = SA_SIGINFO }, segv = { .sa_sigaction = on_sig, .sa_flags = SA_SIGINFO };
    sigaction(SIGUSR1, &lost, 0);
    sigaction(SIGSEGV, &segv, &old);
    g_sig = 0;
    if (!sigsetjmp(g_back, 1)) raise(SIGUSR1);
    sigaction(SIGSEGV, &old, 0);
    check("traps: a handler that returns to no address at all faults in the program", g_sig == SIGSEGV);
}

/* ---- Addresses ---- */

typedef struct { unsigned long code, heap, map, stack; } where_t;

static int tell_where(void) {
    where_t w = { (unsigned long)&tell_where, (unsigned long)syscall(SYS_brk, 0), (unsigned long)mmap(0, 4096, PROT_READ, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0), (unsigned long)&w };
    return write(1, &w, sizeof(w)) != sizeof(w);
}

static where_t ask_where(int fixed) {
    where_t w = { 0, 0, 0, 0 };
    int out[2];
    if (pipe(out)) return w;
    fflush(stdout);
    pid_t c = fork();
    if (c == 0) {
        dup2(out[1], 1);
        if (fixed) personality(ADDR_NO_RANDOMIZE);
        execl("/proc/self/exe", "loaders", "where", (char*)0);
        _exit(1);
    }
    close(out[1]);
    if (read(out[0], &w, sizeof(w)) != sizeof(w)) w.stack = 0;
    close(out[0]);
    status_of(c);
    return w;
}

static void addresses(void) {
    char b[16] = "";
    where_t a = ask_where(0), c = ask_where(0), f = ask_where(1), g = ask_where(1);
    extern const char __ehdr_start[];
    int pie = (unsigned long)__ehdr_start > 0x10000000;
    check("addresses: the stack, mmap, and the heap move from one run to the next",
          a.stack && c.stack && a.stack != c.stack && a.map != c.map && a.heap != c.heap);
    check("addresses: so does a position-independent program, and no other", pie == (a.code != c.code));
    check("addresses: not with ADDR_NO_RANDOMIZE", f.stack && !memcmp(&f, &g, sizeof(f)));
    check("addresses: the kernel says it randomizes them", slurp("/proc/sys/kernel/randomize_va_space", b, sizeof(b)) == 2 && b[0] == '2');
}

/* ---- The vDSO ---- */

static void* vdso_symbol(const char* base, const char* want) {
    const Elf64_Ehdr* eh = (const Elf64_Ehdr*)base;
    const Elf64_Phdr* ph = (const Elf64_Phdr*)(base + eh->e_phoff);
    const Elf64_Dyn* dyn = 0;
    for (int i = 0; i < eh->e_phnum; i++) if (ph[i].p_type == PT_DYNAMIC) dyn = (const Elf64_Dyn*)(base + ph[i].p_offset);
    const char* str = 0;
    const Elf64_Sym* sym = 0;
    for (; dyn && dyn->d_tag; dyn++) {
        if (dyn->d_tag == DT_STRTAB) str = base + dyn->d_un.d_ptr;
        if (dyn->d_tag == DT_SYMTAB) sym = (const Elf64_Sym*)(base + dyn->d_un.d_ptr);
    }
    for (int i = 1; str && sym && i < 32 && (const char*)&sym[i] < str; i++) {
        if (!strcmp(str + sym[i].st_name, want)) return (void*)(uintptr_t)(base + sym[i].st_value);
    }
    return 0;
}

static void vdso(void) {
    const char* base = (const char*)getauxval(AT_SYSINFO_EHDR);
    char line[512];
    int mapped = 0;
    FILE* f = fopen("/proc/self/maps", "r");
    while (f && fgets(line, sizeof(line), f)) {
        unsigned long lo, hi;
        char prot[8];
        if (strstr(line, "[vdso]") && sscanf(line, "%lx-%lx %7s", &lo, &hi, prot) == 3) mapped = lo == (unsigned long)base && !strcmp(prot, "r-xp");
    }
    if (f) fclose(f);
    check("vdso: there is one, where the auxiliary vector and maps say", base && mapped && !memcmp(base, "\177ELF", 4));
    if (!base) return;
    int (*now)(int, struct timespec*) = (int (*)(int, struct timespec*))vdso_symbol(base, "__vdso_clock_gettime");
    long (*cpu)(unsigned*, unsigned*, void*) = (long (*)(unsigned*, unsigned*, void*))vdso_symbol(base, "__vdso_getcpu");
    struct timespec a, b, c;
    unsigned n = 99999;
    int ok = now && syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &a) == 0 && now(CLOCK_MONOTONIC, &b) == 0 &&
             syscall(SYS_clock_gettime, CLOCK_MONOTONIC, &c) == 0;
#define NS(t) ((t).tv_sec * 1000000000LL + (t).tv_nsec)
    check("vdso: its clock is the system call's", ok && NS(a) <= NS(b) && NS(b) <= NS(c));
    check("vdso: it knows the CPU", cpu && cpu(&n, 0, 0) == 0 && n < 8192);
}

/* ---- The machine ---- */

static void machine(void) {
    static char b[65536];
    struct utsname u;
    uname(&u);
    int n = slurp("/proc/version", b, sizeof(b));
    check("machine: uname and /proc/version agree", n > 0 && strstr(b, u.release) && strstr(b, u.version));
    n = slurp("/proc/sys/kernel/osrelease", b, sizeof(b));
    check("machine: and /proc/sys", n > 1 && !strncmp(b, u.release, (size_t)n - 1));
    check("machine: nothing says laplace", !strcasestr(u.nodename, "laplace") && !strcasestr(u.release, "laplace") &&
          !strcasestr(u.version, "laplace"));
    n = slurp("/proc/cpuinfo", b, sizeof(b));
    check("machine: /proc/cpuinfo has a CPU with flags", n > 0 && strstr(b, "model name\t: ") && strstr(b, " sse2 ") && strstr(b, " lm "));
    n = slurp("/proc/meminfo", b, sizeof(b));
    check("machine: /proc/meminfo has at least a gigabyte", n > 0 && !strncmp(b, "MemTotal:", 9) && atol(b + 9) > 1 << 20);
    int self = 0, init = 0, fd = 0;
    DIR* d = opendir("/proc");
    for (struct dirent* e; d && (e = readdir(d));) {
        self += atoi(e->d_name) == getpid();
        init += !strcmp(e->d_name, "self");
    }
    if (d) closedir(d);
    d = opendir("/proc/self/fd");
    for (struct dirent* e; d && (e = readdir(d));) fd += !strcmp(e->d_name, "1");
    if (d) closedir(d);
    check("machine: /proc lists processes, and their descriptors", self == 1 && init == 1 && fd == 1);
    n = slurp("/proc/self/stat", b, sizeof(b));
    char st;
    int pid, ppid;
    char* p = n > 0 ? strrchr(b, ')') : 0;
    check("machine: /proc/self/stat parses", p && sscanf(b, "%d", &pid) == 1 && sscanf(p + 1, " %c %d", &st, &ppid) == 2 &&
          pid == getpid() && ppid == getppid() && st == 'R');
}

int main(int argc, char** argv) {
    if (argc > 2 && !strcmp(argv[1], "two")) return stage(argc, argv);
    if (argc > 1 && !strcmp(argv[1], "where")) return tell_where();
    if (argc > 1 && !strcmp(argv[1], "wait")) {
        char b;
        while (read(0, &b, 1) > 0) { }
        return 7;
    }
    if (argc > 1 && !strcmp(argv[1], "seven")) {
        pid_t c = fork();
        if (c == 0) _exit(0);
        int st;
        while (waitpid(c, &st, 0) < 0 && errno == EINTR) { }
        return 7;
    }
    if (argc > 1 && !strcmp(argv[1], "script-arg")) {
        return argc == 4 && strstr(argv[0], "/interp") && !strcmp(argv[2], "./script") && !strcmp(argv[3], "tail") ? 9 : 10;
    }
    programs();
    shared();
    tracing();
    traps();
    addresses();
    vdso();
    machine();
    printf("loaders: done\n");
    return 0;
}
