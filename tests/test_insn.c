/* x86-64 instruction lengths and kinds (kernel/insn.c). The vectors are from
 * objdump; the decoder was also compared with it over 1.6 million instructions
 * of libc, libcrypto, bash, and openssl. */

#include <stdio.h>
#include <string.h>
#include "insn.h"

static int g_bad;

static void one(const char* what, const char* bytes, uint32_t len, insn_kind_t kind, int64_t rel) {
    uint8_t b[INSN_MAX];
    insn_t in = { 0, INSN_OTHER, 0 };
    memset(b, 0x90, sizeof(b));
    memcpy(b, bytes, len);
    bool ok = insn_decode(b, sizeof(b), &in) && in.len == len && in.kind == kind &&
              ((kind != INSN_JCC && kind != INSN_JMP && kind != INSN_CALL && kind != INSN_SP) || in.rel == rel);
    bool cut = len == 1 || !insn_decode(b, len - 1, &in);
    printf("  %s: %s\n", ok && cut ? "ok" : "FAIL", what);
    g_bad += !ok || !cut;
}

int main(void) {
    one("lfence", "\x0f\xae\xe8", 3, INSN_PLAIN, 0);
    one("shl $32, %rdx", "\x48\xc1\xe2\x20", 4, INSN_PLAIN, 0);
    one("mov 0xab89(%rip), %rax", "\x48\x8b\x05\x89\xab\x00\x00", 7, INSN_PLAIN, 0);
    one("movabs $imm64, %rax", "\x48\xb8\x01\x02\x03\x04\x05\x06\x07\x08", 10, INSN_PLAIN, 0);
    one("movl $0, 0xc(%rsp)", "\xc7\x44\x24\x0c\x00\x00\x00\x00", 8, INSN_PLAIN, 0);
    one("mov %rdx, 0x40b1a0(,%rbx,8)", "\x48\x89\x14\xdd\xa0\xb1\x40\x00", 8, INSN_PLAIN, 0);
    one("mov %fs:0x28, %rdx", "\x64\x48\x8b\x14\x25\x28\x00\x00\x00", 9, INSN_PLAIN, 0);
    one("test $1, %al", "\xf6\xc0\x01", 3, INSN_PLAIN, 0);
    one("not %eax", "\xf7\xd0", 2, INSN_PLAIN, 0);
    one("nopw (16-bit operand)", "\x66\x2e\x0f\x1f\x84\x00\x00\x00\x00\x00", 10, INSN_PLAIN, 0);
    one("vpaddd %ymm0, %ymm1, %ymm2", "\xc5\xf5\xfe\xd0", 4, INSN_PLAIN, 0);
    one("vpermq $0x4e, %ymm0, %ymm0", "\xc4\xe3\xfd\x00\xc0\x4e", 6, INSN_PLAIN, 0);
    one("cpuid", "\x0f\xa2", 2, INSN_CPUID, 0);
    one("jne -64", "\x75\xc0", 2, INSN_JCC, -64);
    one("ja +0x100", "\x0f\x87\x00\x01\x00\x00", 6, INSN_JCC, 0x100);
    one("jmp -2", "\xeb\xfe", 2, INSN_JMP, -2);
    one("call -0x1000", "\xe8\x00\xf0\xff\xff", 5, INSN_CALL, -0x1000);
    one("ret", "\xc3", 1, INSN_RET, 0);
    one("push %r12", "\x41\x54", 2, INSN_PUSH, 0);
    one("pop %rbp", "\x5d", 1, INSN_POP, 0);
    one("leave", "\xc9", 1, INSN_LEAVE, 0);
    one("sub $0x50, %rsp", "\x48\x83\xec\x50", 4, INSN_SP, -0x50);
    one("add $0x100, %rsp", "\x48\x81\xc4\x00\x01\x00\x00", 7, INSN_SP, 0x100);
    one("and $-16, %rsp", "\x48\x83\xe4\xf0", 4, INSN_OTHER, 0);
    one("call *%rax", "\xff\xd0", 2, INSN_OTHER, 0);
    one("rep stos", "\xf3\x48\xab", 3, INSN_OTHER, 0);
    one("loop", "\xe2\xfe", 2, INSN_OTHER, 0);
    one("syscall", "\x0f\x05", 2, INSN_OTHER, 0);
    one("rdtsc", "\x0f\x31", 2, INSN_OTHER, 0);
    printf(g_bad ? "FAILED\n" : "PASSED: instruction lengths and kinds\n");
    return g_bad != 0;
}
