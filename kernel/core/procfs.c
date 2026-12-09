/* Laplace core: what programs read under /proc and /sys. See include/core/procfs.h. */

#include "core/procfs.h"
#include "core/proc.h"
#include "core/files.h"
#include "core/mm.h"
#include "core/vm.h"
#include "core/cpu.h"
#include "core/clock.h"
#include "core/ptrace.h"

void* memset(void* dst, int c, size_t n);
void* memcpy(void* dst, const void* src, size_t n);

const char* const g_uname[6] = { "Linux", "localhost", "6.1.0-28-amd64",
                                 "#1 SMP PREEMPT_DYNAMIC Debian 6.1.119-1 (2024-11-22)", "x86_64", "(none)" };

enum {
    /* links */
    L_EXE = 1, L_FD, L_CWD, L_ROOT, L_SELF, L_THREAD_SELF, L_MOUNTS,
    /* directories */
    D_PROC, D_PID, D_FD, D_TASK, D_LISTED,
    /* files of a process */
    F_STATUS, F_COMM, F_MAPS, F_CMDLINE, F_ENVIRON, F_STAT, F_STATM, F_PIDMOUNTS, F_MOUNTINFO, F_CGROUP, F_LIMITS,
    F_WCHAN, F_OOM, F_LOGINUID,
    /* the machine's */
    F_CPUINFO, F_MEMINFO, F_VERSION, F_UPTIME, F_LOADAVG, F_MSTAT, F_FILESYSTEMS, F_BOOTID, F_UUID, F_RANDOMIZE, F_CONST,
    M_MEM,
};

typedef struct {
    const char* name;
    uint32_t    id;
    const char* text;       /* F_CONST */
} entry_t;

static const entry_t g_pid[] = {
    { "cgroup", F_CGROUP, 0 }, { "cmdline", F_CMDLINE, 0 }, { "comm", F_COMM, 0 }, { "cwd", L_CWD, 0 },
    { "environ", F_ENVIRON, 0 }, { "exe", L_EXE, 0 }, { "fd", D_FD, 0 }, { "limits", F_LIMITS, 0 },
    { "loginuid", F_LOGINUID, 0 }, { "maps", F_MAPS, 0 }, { "mem", M_MEM, 0 }, { "mountinfo", F_MOUNTINFO, 0 },
    { "mounts", F_PIDMOUNTS, 0 }, { "oom_score_adj", F_OOM, 0 }, { "root", L_ROOT, 0 }, { "stat", F_STAT, 0 },
    { "statm", F_STATM, 0 }, { "status", F_STATUS, 0 }, { "task", D_TASK, 0 }, { "wchan", F_WCHAN, 0 },
};

static const entry_t g_top[] = {
    { "cpuinfo", F_CPUINFO, 0 }, { "filesystems", F_FILESYSTEMS, 0 }, { "loadavg", F_LOADAVG, 0 },
    { "meminfo", F_MEMINFO, 0 }, { "mounts", L_MOUNTS, 0 }, { "self", L_SELF, 0 }, { "stat", F_MSTAT, 0 },
    { "sys", D_LISTED, 0 }, { "thread-self", L_THREAD_SELF, 0 }, { "uptime", F_UPTIME, 0 },
    { "version", F_VERSION, 0 },
};

/* The rest, by whole path; their directories follow from them. */
static const entry_t g_paths[] = {
    { "/proc/sys/fs/file-max", F_CONST, "9223372036854775807\n" },
    { "/proc/sys/fs/pipe-max-size", F_CONST, "1048576\n" },
    { "/proc/sys/kernel/cap_last_cap", F_CONST, "40\n" },
    { "/proc/sys/kernel/core_pattern", F_CONST, "core\n" },
    { "/proc/sys/kernel/hostname", F_CONST, 0 },
    { "/proc/sys/kernel/ngroups_max", F_CONST, "65536\n" },
    { "/proc/sys/kernel/osrelease", F_CONST, 0 },
    { "/proc/sys/kernel/ostype", F_CONST, 0 },
    { "/proc/sys/kernel/pid_max", F_CONST, "4194304\n" },
    { "/proc/sys/kernel/random/boot_id", F_BOOTID, 0 },
    { "/proc/sys/kernel/random/uuid", F_UUID, 0 },
    { "/proc/sys/kernel/randomize_va_space", F_RANDOMIZE, 0 },
    { "/proc/sys/kernel/threads-max", F_CONST, "15000\n" },
    { "/proc/sys/kernel/version", F_CONST, 0 },
    { "/proc/sys/kernel/yama/ptrace_scope", F_CONST, "0\n" },
    { "/proc/sys/net/core/somaxconn", F_CONST, "4096\n" },
    { "/proc/sys/vm/max_map_count", F_CONST, "65530\n" },
    { "/proc/sys/vm/mmap_min_addr", F_CONST, "65536\n" },
    { "/proc/sys/vm/overcommit_memory", F_CONST, "0\n" },
    { "/sys/devices/system/cpu/online", F_CONST, "0\n" },
    { "/sys/devices/system/cpu/possible", F_CONST, "0\n" },
    { "/sys/devices/system/cpu/present", F_CONST, "0\n" },
    { "/sys/kernel/mm/transparent_hugepage/enabled", F_CONST, "always madvise [never]\n" },
    { "/sys/kernel/mm/transparent_hugepage/hpage_pmd_size", F_CONST, "2097152\n" },
};

#define COUNT(a) ((uint32_t)(sizeof(a) / sizeof((a)[0])))

static bool eq(const char* a, const char* b) {
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

/* `s` after the prefix `k`, or 0. */
static const char* after(const char* s, const char* k) {
    while (*k) if (*s++ != *k++) return 0;
    return s;
}

static const char* number(const char* s, uint32_t* v) {
    if (*s < '0' || *s > '9' || (*s == '0' && s[1] >= '0' && s[1] <= '9')) return 0;
    *v = 0;
    while (*s >= '0' && *s <= '9') {
        if (*v > 100000000) return 0;
        *v = *v * 10 + (uint32_t)(*s++ - '0');
    }
    return s;
}

static void set(pf_node_t* n, uint32_t id) {
    n->id = id;
    n->kind = id <= L_MOUNTS ? PF_LINK : id <= D_LISTED ? PF_DIR : id == M_MEM ? PF_MEM : PF_FILE;
}

/* The directory of g_paths `path` names; fd holds where its name ends. */
static bool listed_dir(const char* path, pf_node_t* n) {
    for (uint32_t i = 0; i < COUNT(g_paths); i++) {
        const char* r = after(g_paths[i].name, path);
        if (!r || *r != '/') continue;
        set(n, D_LISTED);
        n->fd = (int32_t)(i << 16 | (uint32_t)(r - g_paths[i].name));
        return true;
    }
    return false;
}

bool procfs_find(process_t* reader, const char* given, pf_node_t* n) {
    /* One slash where several are, none at the end. */
    char path[128];
    uint32_t k = 0;
    for (const char* c = given; *c; c++) {
        if (*c == '/' && k && path[k - 1] == '/') continue;
        if (k == sizeof(path) - 1) return false;
        path[k++] = *c;
    }
    bool slash = k > 1 && path[k - 1] == '/';
    if (slash) k--;
    path[k] = 0;
    memset(n, 0, sizeof(*n));
    const char* s;
    if ((s = after(path, "/dev/fd/")) != 0 || eq(path, "/dev/stdin") || eq(path, "/dev/stdout") ||
        eq(path, "/dev/stderr")) {
        uint32_t fd = eq(path, "/dev/stdout") ? 1 : eq(path, "/dev/stderr") ? 2 : 0;
        if (s && (!(s = number(s, &fd)) || *s)) return false;
        n->t = reader;
        n->fd = (int32_t)fd;
        if (!files_fd_open(reader, n->fd)) return false;
        set(n, L_FD);
        return true;
    }
    for (uint32_t i = 0; i < COUNT(g_paths); i++) {
        if (!eq(path, g_paths[i].name)) continue;
        set(n, g_paths[i].id);
        n->fd = (int32_t)i;
        return !slash;
    }
    if (!(s = after(path, "/proc"))) return after(path, "/sys") ? listed_dir(path, n) : false;
    if (!*s) {
        set(n, D_PROC);
        return true;
    }
    if (*s++ != '/') return false;
    for (uint32_t i = 0; i < COUNT(g_top); i++) {
        if (!eq(s, g_top[i].name)) continue;
        if (g_top[i].id == D_LISTED) return listed_dir(path, n);
        n->t = reader;
        set(n, g_top[i].id);
        if (slash && (n->id == L_SELF || n->id == L_THREAD_SELF)) set(n, D_PID);
        return true;
    }
    const char* r;
    uint32_t pid;
    if ((r = after(s, "self/")) != 0) {
        n->t = proc_by_pid(reader->tgid);
        if (!n->t) n->t = reader;
    } else if ((r = after(s, "thread-self/")) != 0) {
        n->t = reader;
    } else if ((r = number(s, &pid)) != 0 && (*r == 0 || *r == '/')) {
        n->t = proc_by_pid(pid);
        if (!n->t) return false;
        if (!*r++) {
            set(n, D_PID);
            return true;
        }
    } else {
        return listed_dir(path, n);
    }
    const char* t = after(r, "task/");
    if (t && (t = number(t, &pid)) != 0 && (*t == 0 || *t == '/')) {
        process_t* th = proc_by_pid(pid);
        if (!th || th->tgid != n->t->tgid) return false;
        n->t = th;
        if (!*t++) {
            set(n, D_PID);
            return true;
        }
        r = t;
    }
    if ((t = after(r, "fd/")) != 0) {
        uint32_t fd;
        if (!(t = number(t, &fd)) || *t || !files_fd_open(n->t, (int32_t)fd)) return false;
        n->fd = (int32_t)fd;
        set(n, L_FD);
        return true;
    }
    for (uint32_t i = 0; i < COUNT(g_pid); i++) {
        if (!eq(r, g_pid[i].name)) continue;
        set(n, g_pid[i].id);
        return true;
    }
    return false;
}

/* ---- Text ---- */

static char     g_text[65536];
static uint32_t g_len;

static void put(char c) { if (g_len < sizeof(g_text)) g_text[g_len++] = c; }
static void text(const char* s) { while (*s) put(*s++); }
static void num(uint64_t v, uint32_t base, int width, char pad) {
    char b[24];
    int n = 0;
    do { b[n++] = "0123456789abcdef"[v % base]; v /= base; } while (v);
    for (int i = n; i < width; i++) put(pad);
    while (n) put(b[--n]);
}
static void dec(uint64_t v) { num(v, 10, 1, '0'); }
static void field(const char* name, uint64_t v) { text(name); text(":\t"); dec(v); text("\n"); }
static void kb(const char* name, uint64_t pages) {
    uint32_t at = g_len;
    text(name);
    while (g_len - at < 16) put(' ');
    num(pages * 4, 10, 8, ' ');
    text(" kB\n");
}
static void hundredths(uint64_t ns) { dec(ns / 1000000000); put('.'); num(ns / 10000000 % 100, 10, 2, '0'); }

static void comm(const process_t* t) { for (int i = 0; i < 15 && t->name[i]; i++) put(t->name[i]); }

static uint64_t space_bytes(const process_t* t) {
    uint64_t size = 0;
    for (vm_region_t* r = t->address_space ? t->address_space->regions : 0; r; r = r->next) {
        size += r->end_addr - r->start_addr;
    }
    return size;
}

/* Its own pages. Not a file's, which a restored keyframe maps anew. */
static void count_page(void* c, uint64_t va, uint64_t phys, pte_t pte) {
    (void)va;
    (void)phys;
    if (!(pte & PAGE_FILE)) ++*(uint64_t*)c;
}
static uint64_t resident(const process_t* t) {
    uint64_t n = 0;
    if (t->address_space) vmm_for_each_page(t->address_space, count_page, &n);
    return n;
}

static char state_of(const process_t* reader, const process_t* t) {
    if (t->state == PROCESS_STATE_ZOMBIE) return 'Z';
    if (ptrace_stopped(t)) return 't';
    return t == reader || t->state != PROCESS_STATE_BLOCKED ? 'R' : 'S';
}

static void status(process_t* reader, process_t* t) {
    char st = state_of(reader, t);
    text("Name:\t"); comm(t);
    text("\nUmask:\t"); num(files_umask(t), 8, 4, '0');
    text("\nState:\t"); put(st);
    text(st == 'Z' ? " (zombie)\n" : st == 't' ? " (tracing stop)\n" : st == 'R' ? " (running)\n" : " (sleeping)\n");
    field("Tgid", t->tgid);
    field("Ngid", 0);
    field("Pid", (uint64_t)t->pid);
    field("PPid", (uint64_t)t->ppid);
    field("TracerPid", ptrace_tracer(t));
    text("Uid:\t0\t0\t0\t0\nGid:\t0\t0\t0\t0\nFDSize:\t64\nGroups:\t0 \n");
    field("NStgid", t->tgid);
    field("NSpid", (uint64_t)t->pid);
    if (st != 'Z') {
        text("VmPeak:\t"); num(space_bytes(t) >> 10, 10, 8, ' ');
        text(" kB\nVmSize:\t"); num(space_bytes(t) >> 10, 10, 8, ' ');
        text(" kB\nVmRSS:\t"); num(resident(t) * 4, 10, 8, ' ');
        text(" kB\n");
    }
    field("Threads", proc_group_size(t->tgid));
    text("CapInh:\t0000000000000000\nCapPrm:\t000001ffffffffff\nCapEff:\t000001ffffffffff\n"
         "CapBnd:\t000001ffffffffff\nCapAmb:\t0000000000000000\nNoNewPrivs:\t0\nSeccomp:\t0\nSeccomp_filters:\t0\n"
         "Speculation_Store_Bypass:\tthread vulnerable\nCpus_allowed:\t1\nCpus_allowed_list:\t0\n"
         "Mems_allowed:\t1\nMems_allowed_list:\t0\n");
}

static void maps(process_t* t) {
    for (vm_region_t* r = t->address_space ? t->address_space->regions : 0; r; r = r->next) {
        uint32_t at = g_len;
        num(r->start_addr, 16, 8, '0'); put('-'); num(r->end_addr, 16, 8, '0');
        put(' ');
        put(r->flags & VMM_FLAG_READ ? 'r' : '-');
        put(r->flags & VMM_FLAG_WRITE ? 'w' : '-');
        put(r->flags & VMM_FLAG_EXEC ? 'x' : '-');
        put(files_shared_region(r) ? 's' : 'p');
        char name[320];
        uint64_t off = 0;
        uint32_t ino = 0;
        files_region_name(t, r, name, &off, &ino);
        put(' '); num(off, 16, 8, '0');
        text(ino ? " 08:01 " : " 00:00 ");
        dec(ino);
        put(' ');
        if (name[0]) {
            while (g_len - at < 73) put(' ');
            text(name);
        }
        put('\n');
    }
}

/* [lo, hi) of t's memory: its arguments or environment. */
static void memory(process_t* t, uint64_t lo, uint64_t hi) {
    if (t->state == PROCESS_STATE_ZOMBIE || hi <= lo) return;
    uint64_t n = hi - lo < sizeof(g_text) ? hi - lo : sizeof(g_text);
    if (uaccess_read(t->address_space, lo, g_text, n)) g_len = (uint32_t)n;
}

static void stat(process_t* reader, process_t* t) {
    dec((uint64_t)t->pid); text(" ("); comm(t); text(") "); put(state_of(reader, t)); put(' ');
    dec((uint64_t)t->ppid); put(' '); dec(t->tgid); put(' '); dec(t->tgid);
    text(" 34816 "); dec(t->tgid);                          /* tty, tpgid */
    text(" 4194304 0 0 0 0 1 0 0 0 20 0 "); dec(proc_group_size(t->tgid));
    text(" 0 1 "); dec(space_bytes(t)); put(' ');           /* itrealvalue, starttime, vsize */
    dec(resident(t));
    uint64_t entry = proc_arch(t)->at_entry;               /* what keyframes hold */
    text(" 18446744073709551615 "); dec(entry & ~0xFFFULL); put(' '); dec(entry); put(' ');
    dec(proc_arch(t)->arg_start & ~15ULL);
    text(" 0 0 0 0 0 0 0 0 0 17 0 0 0 0 0 0 0 0 ");         /* to end_data */
    dec(proc_arch(t)->brk_start); put(' ');
    dec(proc_arch(t)->arg_start); put(' '); dec(proc_arch(t)->arg_end); put(' ');
    dec(proc_arch(t)->arg_end); put(' '); dec(proc_arch(t)->env_end);
    text(" 0\n");
}

static void cpuinfo(void) {
    static const struct { uint8_t leaf, reg, bit; const char* name; } flags[] = {
        /* leaf 0: 1; 1: 0x80000001; 2: 7. In the order Linux prints them. */
        { 0, 3, 0, "fpu" }, { 0, 3, 1, "vme" }, { 0, 3, 2, "de" }, { 0, 3, 3, "pse" }, { 0, 3, 4, "tsc" },
        { 0, 3, 5, "msr" }, { 0, 3, 6, "pae" }, { 0, 3, 7, "mce" }, { 0, 3, 8, "cx8" }, { 0, 3, 9, "apic" },
        { 0, 3, 11, "sep" }, { 0, 3, 12, "mtrr" }, { 0, 3, 13, "pge" }, { 0, 3, 14, "mca" }, { 0, 3, 15, "cmov" },
        { 0, 3, 16, "pat" }, { 0, 3, 17, "pse36" }, { 0, 3, 19, "clflush" }, { 0, 3, 23, "mmx" },
        { 0, 3, 24, "fxsr" }, { 0, 3, 25, "sse" }, { 0, 3, 26, "sse2" }, { 1, 3, 11, "syscall" },
        { 1, 3, 20, "nx" }, { 1, 3, 26, "pdpe1gb" }, { 1, 3, 27, "rdtscp" }, { 1, 3, 29, "lm" },
        { 0, 2, 0, "pni" }, { 0, 2, 1, "pclmulqdq" }, { 0, 2, 9, "ssse3" }, { 0, 2, 12, "fma" },
        { 0, 2, 13, "cx16" }, { 0, 2, 19, "sse4_1" }, { 0, 2, 20, "sse4_2" }, { 0, 2, 22, "movbe" },
        { 0, 2, 23, "popcnt" }, { 0, 2, 25, "aes" }, { 0, 2, 26, "xsave" }, { 0, 2, 28, "avx" },
        { 0, 2, 29, "f16c" }, { 1, 2, 0, "lahf_lm" }, { 1, 2, 5, "abm" }, { 1, 2, 6, "sse4a" },
        { 1, 2, 8, "3dnowprefetch" }, { 2, 1, 3, "bmi1" }, { 2, 1, 5, "avx2" }, { 2, 1, 8, "bmi2" },
        { 2, 1, 9, "erms" }, { 2, 1, 19, "adx" }, { 2, 1, 23, "clflushopt" }, { 2, 1, 29, "sha_ni" },
        { 2, 3, 4, "fsrm" },
    };
    uint32_t r[4], l[3][4];
    char s[52];
    cpu_cpuid_lookup(1, 0, l[0]);
    cpu_cpuid_lookup(0x80000001, 0, l[1]);
    cpu_cpuid_lookup(7, 0, l[2]);
    cpu_cpuid_lookup(0, 0, r);
    uint32_t v[3] = { r[1], r[3], r[2] }, max = r[0];
    memcpy(s, v, 12);
    s[12] = 0;
    uint32_t a = l[0][0], fam = a >> 8 & 15, model = a >> 4 & 15;
    if (fam == 6 || fam == 15) model |= (a >> 16 & 15) << 4;
    if (fam == 15) fam += a >> 20 & 255;
    text("processor\t: 0\nvendor_id\t: "); text(s);
    text("\ncpu family\t: "); dec(fam);
    text("\nmodel\t\t: "); dec(model);
    for (uint32_t i = 0; i < 3; i++) {
        cpu_cpuid_lookup(0x80000002 + i, 0, r);
        memcpy(s + 16 * i, r, 16);
    }
    s[48] = 0;
    const char* brand = s;
    while (*brand == ' ') brand++;
    text("\nmodel name\t: "); text(brand);
    text("\nstepping\t: "); dec(a & 15);
    uint64_t khz = clock_base()->tsc_hz / 1000;
    text("\ncpu MHz\t\t: "); dec(khz / 1000); put('.'); num(khz % 1000, 10, 3, '0');
    text("\nphysical id\t: 0\nsiblings\t: 1\ncore id\t\t: 0\ncpu cores\t: 1\napicid\t\t: 0\ninitial apicid\t: 0\n"
         "fpu\t\t: yes\nfpu_exception\t: yes\ncpuid level\t: ");
    dec(max);
    text("\nwp\t\t: yes\nflags\t\t:");
    for (uint32_t i = 0; i < COUNT(flags); i++) {
        if (l[flags[i].leaf][flags[i].reg] >> flags[i].bit & 1) { put(' '); text(flags[i].name); }
    }
    text("\nbugs\t\t:\nbogomips\t: "); dec(khz / 500); put('.'); num(khz / 5 % 100, 10, 2, '0');
    text("\nclflush size\t: 64\ncache_alignment\t: 64\naddress sizes\t: ");
    cpu_cpuid_lookup(0x80000008, 0, r);
    dec(r[0] & 255); text(" bits physical, "); dec(r[0] >> 8 & 255); text(" bits virtual\npower management:\n\n");
}

/* A fixed, round amount: how much memory the recorder uses is not the
 * program's to see, nor the same in a replay. */
static void meminfo(void) {
    uint64_t total = PROCFS_MEM_PAGES, used = 0;
    for (uint32_t i = 0; i < proc_count(); i++) {
        if (proc_space_owner(proc_at(i))) used += resident(proc_at(i));
    }
    uint64_t avail = total * 7 / 8 > used ? total * 7 / 8 - used : 0;
    kb("MemTotal:", total);
    kb("MemFree:", avail * 3 / 4);
    kb("MemAvailable:", avail);
    kb("Buffers:", total / 64);
    kb("Cached:", total / 8);
    kb("SwapCached:", 0);
    kb("Active:", total / 16 + used);
    kb("Inactive:", total / 16);
    kb("SwapTotal:", 0);
    kb("SwapFree:", 0);
    kb("AnonPages:", used);
    kb("Mapped:", total / 64);
    kb("CommitLimit:", total / 2);
    kb("Committed_AS:", used);
}

static void uuid(uint64_t a, uint64_t b) {
    num(a >> 32, 16, 8, '0'); put('-'); num(a >> 16 & 0xFFFF, 16, 4, '0');
    put('-'); num(0x4000 | (a & 0xFFF), 16, 4, '0');
    put('-'); num(0x8000 | (b >> 48 & 0x3FFF), 16, 4, '0'); put('-'); num(b & 0xFFFFFFFFFFFFULL, 16, 12, '0');
    put('\n');
}

static uint64_t mix(uint64_t x) {
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ULL;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBULL;
    return x ^ (x >> 31);
}

const char* procfs_text(process_t* reader, const pf_node_t* n, uint32_t* len) {
    static const char mounts[] = "/dev/sda1 / ext4 rw,relatime 0 0\nproc /proc proc rw,nosuid,nodev,noexec,relatime 0 0\n"
                                 "sysfs /sys sysfs rw,nosuid,nodev,noexec,relatime 0 0\n"
                                 "tmpfs /dev/shm tmpfs rw,nosuid,nodev 0 0\n";
    process_t* t = n->t;
    g_len = 0;
    switch (n->id) {
    case F_STATUS: status(reader, t); break;
    case F_COMM: comm(t); put('\n'); break;
    case F_MAPS: maps(t); break;
    case F_CMDLINE: memory(t, proc_arch(t)->arg_start, proc_arch(t)->arg_end); break;
    case F_ENVIRON: memory(t, proc_arch(t)->arg_end, proc_arch(t)->env_end); break;
    case F_STAT: stat(reader, t); break;
    case F_STATM: {
        uint64_t size = space_bytes(t) >> 12, rss = resident(t);
        dec(size); put(' '); dec(rss); text(" 0 0 0 "); dec(rss); text(" 0\n");
        break;
    }
    case F_PIDMOUNTS: text(mounts); break;
    case F_MOUNTINFO:
        text("22 1 8:1 / / rw,relatime shared:1 - ext4 /dev/sda1 rw\n"
             "23 22 0:21 / /proc rw,nosuid,nodev,noexec,relatime shared:12 - proc proc rw\n"
             "24 22 0:22 / /sys rw,nosuid,nodev,noexec,relatime shared:7 - sysfs sysfs rw\n"
             "25 22 0:23 / /dev/shm rw,nosuid,nodev shared:3 - tmpfs tmpfs rw\n");
        break;
    case F_CGROUP: text("0::/init.scope\n"); break;
    case F_LIMITS:
        text("Limit                     Soft Limit           Hard Limit           Units     \n"
             "Max stack size            8388608              8388608              bytes     \n"
             "Max open files            1024                 1024                 files     \n");
        break;
    case F_WCHAN: case F_OOM: text(n->id == F_OOM ? "0\n" : "0"); break;
    case F_LOGINUID: text("4294967295"); break;
    case F_CPUINFO: cpuinfo(); break;
    case F_MEMINFO: meminfo(); break;
    case F_VERSION:
        text("Linux version "); text(g_uname[2]);
        text(" (debian-kernel@lists.debian.org) (gcc-12 (Debian 12.2.0-14) 12.2.0, GNU ld (GNU Binutils for Debian) 2.40) ");
        text(g_uname[3]); put('\n');
        break;
    case F_UPTIME: {
        uint64_t ns = clock_monotonic_ns();
        hundredths(ns); put(' '); hundredths(ns / 2); put('\n');
        break;
    }
    case F_LOADAVG:
        text("0.08 0.03 0.01 1/"); dec(proc_count()); put(' '); dec(proc_next_pid() - 1); put('\n');
        break;
    case F_MSTAT: {
        uint64_t ticks = clock_monotonic_ns() / 10000000;
        for (uint32_t i = 0; i < 2; i++) {
            text(i ? "cpu0 " : "cpu  ");
            dec(ticks / 4); text(" 0 "); dec(ticks / 8); put(' '); dec(ticks / 2); text(" 0 0 0 0 0 0\n");
        }
        text("intr 0\nctxt 0\nbtime "); dec(clock_base()->wall0_ns / 1000000000);
        text("\nprocesses "); dec(proc_next_pid() - 1); text("\nprocs_running 1\nprocs_blocked 0\n");
        break;
    }
    case F_FILESYSTEMS: text("nodev\tsysfs\nnodev\ttmpfs\nnodev\tproc\n\text4\n"); break;
    case F_BOOTID: uuid(mix(clock_base()->wall0_ns), mix(clock_base()->wall0_ns + 1)); break;
    case F_UUID: {
        uint64_t ns = clock_monotonic_ns();
        uuid(mix(ns), mix(ns ^ clock_base()->wall0_ns));
        break;
    }
    case F_RANDOMIZE: text(proc_aslr() ? "2\n" : "0\n"); break;
    case F_CONST: {
        const entry_t* e = &g_paths[n->fd];
        if (e->text) {
            text(e->text);
        } else {
            text(g_uname[after(e->name, "/proc/sys/kernel/ostype") ? 0 : after(e->name, "/proc/sys/kernel/hostname") ? 1 :
                         after(e->name, "/proc/sys/kernel/osrelease") ? 2 : 3]);
            put('\n');
        }
        break;
    }
    default: break;
    }
    *len = g_len;
    return g_text;
}

/* ---- Directories and links ---- */

static uint8_t dtype(uint32_t id) { return id <= L_MOUNTS ? 10 : id <= D_LISTED ? 4 : 8; }

static void put_num(char* out, uint64_t v) {
    char b[24];
    int n = 0, k = 0;
    do { b[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (n) out[k++] = b[--n];
    out[k] = 0;
}

static void copy_name(char* out, const char* s, char end) {
    uint32_t i = 0;
    while (s[i] && s[i] != end && i < 31) { out[i] = s[i]; i++; }
    out[i] = 0;
}

bool procfs_dirent(const pf_node_t* n, uint32_t index, char* name, uint8_t* type) {
    *type = 4;
    if (index < 2) {
        copy_name(name, index ? ".." : ".", 0);
        return true;
    }
    index -= 2;
    switch (n->id) {
    case D_PROC:
        if (index < COUNT(g_top)) {
            copy_name(name, g_top[index].name, 0);
            *type = dtype(g_top[index].id);
            return true;
        }
        index -= COUNT(g_top);
        for (uint32_t i = 0; i < proc_count(); i++) {
            process_t* t = proc_at(i);
            if ((uint32_t)t->pid != t->tgid || index--) continue;
            put_num(name, t->tgid);
            return true;
        }
        return false;
    case D_PID:
        if (index >= COUNT(g_pid)) return false;
        copy_name(name, g_pid[index].name, 0);
        *type = dtype(g_pid[index].id);
        return true;
    case D_TASK:
        for (uint32_t i = 0; i < proc_count(); i++) {
            process_t* t = proc_at(i);
            if (t->tgid != n->t->tgid || index--) continue;
            put_num(name, (uint64_t)t->pid);
            return true;
        }
        return false;
    case D_FD:
        for (int32_t fd = 0; fd < 1024; fd++) {
            if (!files_fd_open(n->t, fd) || index--) continue;
            put_num(name, (uint64_t)fd);
            *type = 10;
            return true;
        }
        return false;
    default: {
        /* g_paths is sorted: the names under one directory are neighbours. */
        const char* dir = g_paths[n->fd >> 16].name;
        uint32_t dl = (uint32_t)n->fd & 0xFFFF;
        char last[32] = "";
        for (uint32_t i = (uint32_t)n->fd >> 16; i < COUNT(g_paths); i++) {
            const char* e = g_paths[i].name;
            for (uint32_t k = 0; k <= dl; k++) if (e[k] != dir[k]) return false;
            char here[32];
            copy_name(here, e + dl + 1, '/');
            if (eq(here, last)) continue;
            copy_name(last, here, 0);
            if (index--) continue;
            copy_name(name, here, 0);
            const char* r = e + dl + 1;
            while (*r && *r != '/') r++;
            *type = *r ? 4 : 8;
            return true;
        }
        return false;
    }
    }
}

uint32_t procfs_readlink(const pf_node_t* n, char* out) {
    switch (n->id) {
    case L_SELF: put_num(out, n->t->tgid); break;
    case L_THREAD_SELF: {
        put_num(out, n->t->tgid);
        uint32_t k = 0;
        while (out[k]) k++;
        memcpy(out + k, "/task/", 6);
        put_num(out + k + 6, (uint64_t)n->t->pid);
        break;
    }
    case L_MOUNTS: copy_name(out, "self/mounts", 0); break;
    case L_ROOT: copy_name(out, "/", 0); break;
    case L_CWD: files_cwd_path(n->t, out, 320); break;
    case L_EXE: files_exe_path(n->t, out); break;
    case L_FD: files_fd_path(n->t, n->fd, out); break;
    default: out[0] = 0;
    }
    uint32_t k = 0;
    while (out[k]) k++;
    return k;
}
