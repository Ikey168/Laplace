/* Laplace core: one process tracing another, as Linux's ptrace does it.
 *
 * Programs use it to look for a debugger (PTRACE_TRACEME fails when there is
 * one), to keep one away (a parent or child that traces them), to run code in
 * another process, and to debug. Laplace's own debuggers are not tracers: they
 * work on the recording, and nothing here shows them.
 *
 * Requests: TRACEME, ATTACH, SEIZE, INTERRUPT, DETACH, KILL; CONT, SYSCALL,
 * SINGLESTEP; PEEK and POKE of text, data, and user; registers, whole or as
 * NT_PRSTATUS and NT_PRFPREG sets; GETSIGINFO, SETOPTIONS, GETEVENTMSG. A
 * tracee stops for every signal, at execve, at system calls (PTRACE_SYSCALL),
 * after a step, and for the fork, clone, exec, and exit events asked for.
 * wait4 reports the stops. Not there: debug registers (they read as 0), LISTEN,
 * SYSEMU, and seccomp.
 *
 * A stopped tracee is blocked in WAIT_TRACE. The rest of its state is in
 * lp_arch_t, so keyframes carry it. Everything happens at kernel entries, or
 * at the #DB a step ends with, which is one: it replays like any other.
 */

#ifndef CORE_PTRACE_H
#define CORE_PTRACE_H

#include <stdint.h>
#include <stdbool.h>
#include "process.h"
#include "core/linux.h"

/* PTRACE_TRACEME by a process with no parent: traced, by no one. */
#define PTRACE_NOBODY 0x7FFFFFFFu

/* t's tracer (a thread's pid), 0 if it has none. */
uint32_t ptrace_tracer(const process_t* t);
bool     ptrace_stopped(const process_t* t);
/* t is traced by a thread of the group `tgid`. */
bool     ptrace_traced_by(const process_t* t, uint32_t tgid);
/* t runs one instruction, then traps. */
bool     ptrace_stepping(const process_t* t);

int64_t    ptrace_syscall(process_t* p, uint64_t req, int64_t pid, uint64_t addr, uint64_t data);
/* process_vm_readv and process_vm_writev. */
int64_t    ptrace_vm_rw(process_t* p, int64_t pid, uint64_t lvec, uint64_t ln, uint64_t rvec, uint64_t rn, bool write);

/* Before p's system call `nr` is handled: true when p stops first (it makes the
 * call again when it runs on). */
bool ptrace_call_enter(process_t* p, uint64_t nr);
/* An instruction of p finished in the kernel (a call, an emulated RDTSC). */
void ptrace_insn_done(process_t* p);
/* Before p runs on: true when it stops instead, for an event, after a call, or
 * after a step. */
bool ptrace_before_user(process_t* p);
/* p is about to get `sig`: true when it stops for its tracer to decide. */
bool ptrace_signal(process_t* p, uint32_t sig);
void ptrace_exec(process_t* p);
void ptrace_forked(process_t* p, process_t* child, uint64_t clone_flags);
/* p goes: the processes it traces run on, or end with PTRACE_O_EXITKILL. */
void ptrace_tracer_gone(process_t* p);

/* wait4 reports t's stop to its tracer: true and the status, once. */
bool ptrace_report(process_t* t, uint32_t* status);

#endif /* CORE_PTRACE_H */
