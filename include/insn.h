/* Laplace: x86-64 instruction lengths, and how control leaves an instruction.
 *
 * The virtual time stamp counter (core/clock.h) asks whether the code between
 * two readings is a short run with no loop in it. This answers one instruction
 * at a time. Pure, host-tested (tests/test_insn.c).
 */

#ifndef INSN_H
#define INSN_H

#include <stdint.h>
#include <stdbool.h>

typedef enum {
    INSN_PLAIN = 0,
    INSN_JCC,          /* conditional, to rip + len + rel */
    INSN_JMP,          /* direct */
    INSN_CALL,         /* direct */
    INSN_RET,
    INSN_PUSH,         /* 8 bytes */
    INSN_POP,
    INSN_LEAVE,
    INSN_SP,           /* rsp += rel */
    INSN_CPUID,
    INSN_OTHER         /* indirect, repeated, trapping, or changes rsp some other way */
} insn_kind_t;

typedef struct {
    uint32_t    len;
    insn_kind_t kind;
    int64_t     rel;
} insn_t;

#define INSN_MAX 15

/* Decode b[0, n). False if it is not an instruction, or longer than n. */
bool insn_decode(const uint8_t* b, uint32_t n, insn_t* out);

#endif /* INSN_H */
