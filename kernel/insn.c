/* Laplace: x86-64 instruction lengths. See include/insn.h. */

#include "insn.h"

/* Per opcode: M has a ModRM byte, then the immediate: 1 (8 bits), 2 (16), z (16
 * or 32 by operand size), v (z, or 64 with REX.W), o (a 64-bit address, 32 with
 * the address-size prefix), e (ENTER's three); x is no instruction. Lower case m
 * is M with an 8-bit immediate, y M with z, g group 3 (an immediate for TEST). */
static const char g_one[257] =
    "MMMM1zxxMMMM1zxx" "MMMM1zxxMMMM1zxx" "MMMM1zxxMMMM1zxx" "MMMM1zxxMMMM1zxx"
    "xxxxxxxxxxxxxxxx" "................" "xxxMxxxxzy1m...." "1111111111111111"
    "mymmMMMMMMMMMMMM" "..........x....." "oooo....1z......" "11111111vvvvvvvv"
    "mm2.xxmye.2..1x." "MMMMxxx.MMMMMMMM" "11111111zzx1...." "....""..gg......MM";
static const char g_two[257] =
    "MMMMx........MxmMMMMMMMMMMMMMMMMMMMMxxxxMMMMMMMM......xxxxxxxxxx"
    "MMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMmmmmMMM.MMxxMMMM"
    "zzzzzzzzzzzzzzzzMMMMMMMMMMMMMMMM...MmMxx...MmMMMMMMMMMMMMMmMMMMM"
    "MMmMmmmM........MMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMM";

bool insn_decode(const uint8_t* b, uint32_t n, insn_t* out) {
    uint32_t i = 0;
    bool op16 = false, addr32 = false, rep = false;
    uint8_t rex = 0;
    out->kind = INSN_PLAIN;
    out->rel = 0;
#define NEED(k) do { if (i + (k) > n || i + (k) > INSN_MAX) return false; } while (0)
    for (;; i++) {
        NEED(1);
        uint8_t c = b[i];
        if (c == 0x66) op16 = true;
        else if (c == 0x67) addr32 = true;
        else if (c == 0xF2 || c == 0xF3) rep = true;
        else if (c != 0x2E && c != 0x36 && c != 0x3E && c != 0x26 && c != 0x64 && c != 0x65 && c != 0xF0) break;
    }
    if ((b[i] & 0xF0) == 0x40) {
        rex = b[i++];
        NEED(1);
    }
    uint8_t op = b[i++];
    char t;
    uint32_t map = 1;
    if (op == 0xC4 || op == 0xC5 || op == 0x62) {                  /* VEX, EVEX */
        uint32_t more = op == 0xC5 ? 1 : op == 0xC4 ? 2 : 3;
        NEED(more + 1);
        map = op == 0xC5 ? 1 : b[i] & (op == 0xC4 ? 31 : 7);
        i += more;
        op = b[i++];
        if (map < 1 || map > 3) return false;
        t = map == 1 ? g_two[op] : map == 2 ? 'M' : 'm';
        if (map == 1 && t == 'z') t = 'M';                          /* opmask moves have Jcc's opcodes */
        if (map == 1 && t == 'x') return false;
        map = 4;
    } else if (op == 0x0F) {
        NEED(1);
        op = b[i++];
        map = 2;
        if (op == 0x38 || op == 0x3A) {
            t = op == 0x38 ? 'M' : 'm';
            NEED(1);
            op = b[i++];
            map = 3;
        } else {
            t = g_two[op];
        }
    } else {
        t = g_one[op];
    }
    if (t == 'x') return false;

    uint8_t modrm = 0;
    if (t == 'M' || t == 'm' || t == 'y' || t == 'g') {
        NEED(1);
        modrm = b[i++];
        uint32_t mod = modrm >> 6, rm = modrm & 7, disp = mod == 1 ? 1 : mod == 2 ? 4 : 0;
        if (mod != 3 && rm == 4) {
            NEED(1);
            if ((b[i++] & 7) == 5 && mod == 0) disp = 4;
        } else if (mod == 0 && rm == 5) {
            disp = 4;
        }
        NEED(disp);
        i += disp;
    }
    uint32_t imm = 0, z = op16 && !(rex & 8) ? 2 : 4;
    uint32_t reg = modrm >> 3 & 7;
    switch (t) {
    case '1': case 'm': imm = 1; break;
    case '2': imm = 2; break;
    case 'z': case 'y': imm = z; break;
    case 'v': imm = (rex & 8) ? 8 : z; break;
    case 'o': imm = addr32 ? 4 : 8; break;
    case 'e': imm = 3; break;
    case 'g': imm = reg < 2 ? (op == 0xF6 ? 1 : z) : 0; break;
    default: break;
    }
    bool branch = (map == 1 && ((op >= 0x70 && op <= 0x7F) || (op >= 0xE0 && op <= 0xE3) || op == 0xE8 || op == 0xE9 ||
                                op == 0xEB)) || (map == 2 && op >= 0x80 && op <= 0x8F);
    if (branch && imm == 2) imm = 4;                                /* 64-bit code has no 16-bit branches */
    NEED(imm);
#undef NEED
    if (imm == 1) out->rel = (int8_t)b[i];
    if (imm == 4) out->rel = (int32_t)((uint32_t)b[i] | (uint32_t)b[i + 1] << 8 | (uint32_t)b[i + 2] << 16 |
                                       (uint32_t)b[i + 3] << 24);
    i += imm;
    out->len = i;

    if (map == 2) {
        if (op >= 0x80 && op <= 0x8F) out->kind = INSN_JCC;
        else if (op == 0xA2) out->kind = INSN_CPUID;
        else if (op == 0x05 || op == 0x34 || op == 0x0B || op == 0x31 || op == 0xA0 || op == 0xA1 ||
                 op == 0xA8 || op == 0xA9) out->kind = INSN_OTHER;
        return true;
    }
    if (map != 1) return true;
    bool to_rsp = (modrm >> 6) == 3 && (modrm & 7) == 4 && !(rex & 1);
    if (op >= 0x50 && op <= 0x57) out->kind = INSN_PUSH;
    else if (op >= 0x58 && op <= 0x5F) out->kind = op == 0x5C && !(rex & 1) ? INSN_OTHER : INSN_POP;
    else if (op == 0x68 || op == 0x6A || op == 0x9C) out->kind = INSN_PUSH;
    else if (op == 0x9D) out->kind = INSN_POP;
    else if (op >= 0x70 && op <= 0x7F) out->kind = INSN_JCC;
    else if (op >= 0xE0 && op <= 0xE3) out->kind = op == 0xE3 ? INSN_JCC : INSN_OTHER;       /* LOOP is a loop */
    else if (op == 0xE8) out->kind = INSN_CALL;
    else if (op == 0xE9 || op == 0xEB) out->kind = INSN_JMP;
    else if (op == 0xC3) out->kind = INSN_RET;
    else if (op == 0xC9) out->kind = INSN_LEAVE;
    else if ((op == 0x81 || op == 0x83) && to_rsp) {
        if (reg == 5) out->rel = -out->rel;
        out->kind = reg == 0 || reg == 5 ? INSN_SP : reg == 7 ? INSN_PLAIN : INSN_OTHER;
    }
    else if ((op == 0x89 || op == 0x01 || op == 0x29 || op == 0x21) && to_rsp) out->kind = INSN_OTHER;
    else if ((op == 0x8B || op == 0x8D || op == 0x03 || op == 0x2B) && reg == 4 && !(rex & 4)) out->kind = INSN_OTHER;
    else if (op == 0x8F) out->kind = INSN_OTHER;
    else if (op == 0xFF) out->kind = reg == 6 ? INSN_PUSH : reg >= 2 ? INSN_OTHER : INSN_PLAIN;
    else if (rep && ((op >= 0xA4 && op <= 0xA7) || (op >= 0xAA && op <= 0xAF))) out->kind = INSN_OTHER;
    else if (op == 0xC2 || op == 0xC8 || (op >= 0xCA && op <= 0xCF) || op == 0xF1 || op == 0xF4 || (op >= 0x6C && op <= 0x6F) ||
             (op >= 0xE4 && op <= 0xE7) || (op >= 0xEC && op <= 0xEF)) out->kind = INSN_OTHER;
    return true;
}
