/* Laplace core: user processes and the round-robin run order (#220).
 *
 * Processes are ring-3 programs loaded from ELF images embedded in the kernel.
 * The process table's order is the scheduler's round-robin order; it is part of
 * every keyframe, so replay walks the processes in the recorded order.
 *
 * The pm_* / process_* functions the checkpoint engine and the divergence
 * sources call (include/process.h, include/process_manager.h) are implemented
 * in kernel/core/proc.c over this table.
 */

#ifndef CORE_PROC_H
#define CORE_PROC_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "process.h"
#include "core/cpu.h"
#include "core/fpu.h"

#define LP_MAX_PROCS     256   /* PM_MAX_PROCESSES; the keyframe format has no cap (#243) */
#define LP_STACK_TOP     0x80000000ULL
#define LP_STACK_PAGES   4

/* An embedded user program (user_images.asm). A Linux program (#238) starts
 * with the System V initial stack (argc, argv, envp, auxv) and a larger stack;
 * a Laplace program's _start takes nothing. */
typedef struct {
    const char*    name;
    const uint8_t* start;
    const uint8_t* end;
    bool           linux_abi;
    uint32_t       ino;              /* a file's: its bytes are at start, or if that is 0 in pages */
} lp_image_t;

const lp_image_t* proc_find_image(const char* name);
const lp_image_t* proc_images(uint32_t* count);

/* Create a process from an image, append it to the table (READY). Returns
 * NULL on a bad image or out of memory. A Linux image gets argv and envp on
 * its initial stack (#240); proc_spawn passes argv = { name }. */
process_t* proc_spawn(const lp_image_t* image);
process_t* proc_spawn_args(const lp_image_t* image, uint32_t argc, const char* const* argv,
                           uint32_t envc, const char* const* envp);

/* Programs passed as Multiboot modules (QEMU -initrd "path args,..."). */
void     proc_register_modules(const uint32_t* mbi);
/* The filesystem seed (#247): the module named `root` (path or last
 * component), else the first that is a cpio archive; NULL if none. */
const lp_image_t* proc_seed_module(const char* root);
uint32_t proc_image_crc(const lp_image_t* image);

/* Remove a process from the table and free it (address space included,
 * unless a thread of its group still uses it). */
void proc_destroy(process_t* p);
/* Threads (#251): p is the first in the table with its address space (the
 * one whose pages keyframes list), and the live threads of a group. */
bool     proc_space_owner(const process_t* p);
uint32_t proc_group_size(uint32_t tgid);
void proc_destroy_all(void);

uint32_t   proc_count(void);
process_t* proc_at(uint32_t index);        /* table order */
process_t* proc_by_pid(uint32_t pid);
int        proc_index(const process_t* p); /* -1 if not in the table */

/* Next READY process after `p` in table order (wrapping, `p` itself last);
 * NULL if none is READY. p may be NULL (start from the head). */
process_t* proc_next_ready(const process_t* p);

/* pid counter, captured in keyframes so a restored machine keeps numbering. */
uint32_t proc_next_pid(void);
void     proc_set_next_pid(uint32_t pid);
/* Use the next pid (fork). */
uint32_t proc_take_pid(void);
/* Processes not yet exited (zombies excluded). */
uint32_t proc_live_count(void);
/* Replace p's program with `image` (#248): a fresh address space, registers,
 * and FPU/TLS state, the arguments and environment on the new stack. On
 * failure p is unchanged. Returns 0 or -errno. */
int      proc_exec(process_t* p, const lp_image_t* image, uint32_t argc, const char* const* argv,
                   uint32_t envc, const char* const* envp);
/* Load programs at random addresses (default), or at the same ones always
 * (noaslr on the command line). */
void     proc_set_aslr(bool on);
bool     proc_aslr(void);
/* Bytes of an image. False past its end. */
bool     proc_image_read(const lp_image_t* image, uint64_t off, void* buf, uint64_t len);

/* Build an empty process with a given pid (restore path). */
process_t* proc_alloc(uint32_t pid, const char* name);
void       proc_append(process_t* p);

/* Per-process architectural state beyond the general registers (#237). */
typedef struct {
    uint64_t fs_base;
    uint64_t gs_base;
    uint64_t clear_child_tid;        /* set_tid_address (#238) */
    uint64_t brk_start;              /* the heap (#239): first byte */
    uint64_t brk_cur;                /*   and the current break */
    /* What the auxiliary vector said (#254), for gdb's qXfer:auxv. */
    uint64_t at_phdr;
    uint64_t at_entry;
    uint64_t at_base;                /* the dynamic loader's, or 0 */
    uint32_t at_phnum;
    uint32_t tracer;                 /* ptrace: the thread that traces it (core/ptrace.h) */
    uint64_t arg_start;              /* its arguments' strings, and the environment's after */
    uint64_t arg_end;
    uint64_t env_end;
    uint32_t pt_flags;
    uint32_t pt_stop;                /* what it stopped for: signal | event << 8 */
    uint32_t pt_msg;                 /* PTRACE_GETEVENTMSG */
    int32_t  orig_rax;               /* the last system call */
    uint16_t interrupted;            /* a signal ended it: it may have to be made again */
    uint16_t no_random;              /* personality(ADDR_NO_RANDOMIZE), for its next execve */
    uint32_t pt_pass;                /* a signal its tracer passed on: delivered next, no stop */
    uint64_t mmap_top;               /* mmap goes down from here; 0: LP_MMAP_TOP */
    uint8_t  fpu[FPU_AREA_MAX];      /* 64-byte aligned: lp_arch_t is */
} __attribute__((aligned(64))) lp_arch_t;

static inline lp_arch_t* proc_arch(const process_t* p) { return (lp_arch_t*)p->arch; }

/* A keyframe context record (one page): the process_context_t at 0, the
 * lp_arch_t at LP_CTX_ARCH_OFFSET. */
#define LP_CTX_ARCH_OFFSET 256
uint32_t proc_context_record(process_t* p, uint8_t* page);
void     proc_context_load(process_t* p, const uint8_t* page);

/* Frame <-> saved context. */
void ctx_from_frame(process_context_t* c, const trap_frame_t* f);
void ctx_to_frame(const process_context_t* c, trap_frame_t* f);

#endif /* CORE_PROC_H */
