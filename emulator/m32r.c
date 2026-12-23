/* M32R/ECU CPU core: decoder, executor, disassembler.
 *
 * Fetch rule (patches that ignore it brick the ECU):
 *   the CPU fetches 32-bit words. If bit 0 (MSB) of the word is 1, the word is ONE 32-bit
 *   instruction. If it is 0, the word is TWO 16-bit instructions. So a 32-bit instruction can only
 *   start on a 4-byte boundary. The MSB of the second half only marks "parallel" execution.
 */
#include "m32r.h"
#include <stdarg.h>
#include <string.h>
#include <math.h>

Cpu cpu;
u8 flash[FLASH_SIZE], ram[RAM_MAX], sfr[SFR_SIZE];
u32 ram_size = 0xC000;
bool halted; const char *halt_why = "";
bool strict_parallel;
int an_limit = 20;
const char *an_name[AN_COUNT] = { "RESERVED_INSN", "ADDRESS_EXC", "BAD_PARALLEL", "UNMAPPED_READ",
    "UNMAPPED_WRITE", "FLASH_WRITE", "EXEC_OUTSIDE_FLASH", "SELF_LOOP", "TRAP" };

void anomaly(int kind, u32 addr, const char *fmt, ...) {
    cpu.an[kind]++;
    if (an_limit <= 0) return;
    an_limit--;
    va_list ap; va_start(ap, fmt);
    printf("[!] %-18s pc=%05X lr=%05X addr=%06X insn#%llu  ", an_name[kind], cpu.pc, cpu.r[14], addr,
           (unsigned long long)cpu.icount);
    vprintf(fmt, ap); va_end(ap); putchar('\n');
}

/* ---------------- memory ---------------- */
static inline u32 be(const u8 *p, int sz) {
    return sz == 4 ? (u32)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3] : sz == 2 ? (u32)p[0] << 8 | p[1] : p[0];
}
static inline void wbe(u8 *p, u32 v, int sz) {
    if (sz == 4) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
    else if (sz == 2) { p[0] = v >> 8; p[1] = v; } else p[0] = v;
}
u32 mem_r(u32 a, int sz) {
    if (a < FLASH_SIZE) return be(flash + a, sz);
    if (a - RAM_BASE < ram_size) return be(ram + (a - RAM_BASE), sz);
    if (a - SFR_BASE < SFR_SIZE) return sfr_r(a - SFR_BASE, sz);
    anomaly(AN_UNMAPPED_R, a, "read%d outside flash/RAM/SFR", sz * 8);
    return 0;
}
void mem_w(u32 a, u32 v, int sz) {
    if (a - RAM_BASE < ram_size) { wbe(ram + (a - RAM_BASE), v, sz); return; }
    if (a - SFR_BASE < SFR_SIZE) { sfr_w(a - SFR_BASE, v, sz); return; }
    if (a < FLASH_SIZE) { anomaly(AN_FLASH_W, a, "write%d %X", sz * 8, v); return; }
    anomaly(AN_UNMAPPED_W, a, "write%d %X outside RAM/SFR", sz * 8, v);
}

/* ---------------- control registers ---------------- */
static void set_psw(u32 v) {
    v &= 0xC1C1u;
    if ((v ^ cpu.psw) & PSW_SM) {
        if (cpu.psw & PSW_SM) { cpu.spu = cpu.r[15]; cpu.r[15] = cpu.spi; }
        else { cpu.spi = cpu.r[15]; cpu.r[15] = cpu.spu; }
    }
    cpu.psw = v;
}
static u32 get_cr(int n) {
    switch (n) {
    case 0: return cpu.psw;
    case 1: return cpu.psw & PSW_C;
    case 2: return cpu.psw & PSW_SM ? cpu.spi : cpu.r[15];
    case 3: return cpu.psw & PSW_SM ? cpu.r[15] : cpu.spu;
    case 6: return cpu.bpc;
    case 7: return cpu.fpsr;
    }
    return 0;
}
static void set_cr(int n, u32 v) {
    switch (n) {
    case 0: set_psw(v); break;
    case 2: if (cpu.psw & PSW_SM) cpu.spi = v; else cpu.r[15] = v; break;
    case 3: if (cpu.psw & PSW_SM) cpu.r[15] = v; else cpu.spu = v; break;
    case 6: cpu.bpc = v; break;
    case 7: cpu.fpsr = v; break;
    }
}
void cpu_exception(u32 vector, u32 bpc) {
    u32 p = cpu.psw, n = (p & PSW_SM);
    if (p & PSW_SM) n |= PSW_BSM;
    if (p & PSW_IE) n |= PSW_BIE;
    if (p & PSW_C) n |= PSW_BC;
    if (vector == 0x80 || vector == 0x10) n &= ~PSW_SM;   /* EI/SBI switch to the interrupt stack */
    set_psw(n);
    cpu.bpc = bpc; cpu.pc = vector;
}
bool cpu_ei(void) {
    if (!(cpu.psw & PSW_IE) || (cpu.pc & 2)) return false;
    cpu_exception(0x80, cpu.pc);
    return true;
}
void cpu_reset(void) {
    u64 an[AN_COUNT]; memcpy(an, cpu.an, sizeof an);
    u64 ic = cpu.icount;
    memset(&cpu, 0, sizeof cpu);
    memcpy(cpu.an, an, sizeof an); cpu.icount = ic;
}

/* ---------------- validity table: is this encoding defined? ---------------- */
static bool valid16(u16 w) {
    int o1 = w >> 12 & 7, d = w >> 8 & 15, o2 = w >> 4 & 15, s = w & 15;
    switch (o1) {
    case 0: return o2 == 6 ? false : o2 == 7 ? d == 0 : o2 == 15 ? d < 8 : true;
    case 1: switch (o2) { case 0: case 2: case 4: case 6: case 8: return true;
            case 9: case 10: { int c = o2 == 9 ? s : d; return c <= 3 || c == 6 || c == 7; }
            case 12: return d == 14 || d == 15;
            case 13: return w == 0x10D6; case 15: return d == 0; } return false;
    case 2: return o2 != 1 && o2 != 15;
    case 3: return o2 < 8;
    case 4: case 6: return true;
    case 5: if ((o2 >> 1) < 3) return true;
            if (o2 == 15) return s <= 2; if (o2 == 7) return s <= 1;
            return w == 0x5080 || w == 0x5090;
    case 7: return w == 0x7000 || d == 1 || d == 2 || d >= 12;
    }
    return false;
}
static u8 v16[0x8000];                         /* cached valid16(): 1 = defined, 2 = undefined */
static inline bool ok16(u16 w) { if (!v16[w]) v16[w] = valid16(w) ? 1 : 2; return v16[w] == 1; }
static bool valid32(u32 w) {
    int o1 = w >> 28, d = w >> 24 & 15, o2 = w >> 20 & 15, s = w >> 16 & 15; u32 i = w & 0xFFFF;
    switch (o1) {
    case 8: return ((o2 == 4 || o2 == 5) && d == 0) || o2 == 8 || o2 == 10 || (o2 >= 12 && o2 <= 14);
    case 9: return (o2 < 4 && i == 0) || o2 == 8 || o2 == 10 || o2 == 12 || (o2 == 15 && s == 0);
    case 10: return o2 == 0 || o2 == 2 || o2 == 4 || ((o2 == 6 || o2 == 7) && d < 8) || (o2 >= 8 && o2 <= 12);
    case 11: return o2 < 2 || (d == 0 && o2 >= 8 && o2 <= 13);
    case 13: if (o2 == 12) return s == 0;
             if (o2 == 0) { u32 f = i & 0xF0FF; return f == 0 || f == 0x40 || f == 0xC0 || f == 0xD0 ||
                 f == 0x1000 || f == 0x2000 || f == 0x3000 || f == 0x3040 || f == 0x4000 || f == 0x4040 || f == 0x4080 || f == 0x40C0; }
             return false;
    case 14: return true;
    case 15: return d >= 12;
    }
    return false;
}
bool insn_valid(u32 pc, int *len) {
    u32 w = mem_r(pc & ~3u, 4);
    if (!(pc & 2) && (w >> 31)) { *len = 4; return valid32(w); }
    *len = 2;
    return valid16(pc & 2 ? w & 0x7FFF : w >> 16);
}

/* ---------------- execute ---------------- */
#define R(n) cpu.r[n]
static inline void setc(bool c) { cpu.psw = (cpu.psw & ~PSW_C) | (c ? PSW_C : 0); }
static inline s32 sx16(u32 v) { return (s16)v; }
static bool aligned(u32 a, int sz, u32 ipc) {
    if (!(a & (sz - 1))) return true;
    cpu.pc = ipc;
    anomaly(AN_AE, a, "misaligned %d-bit access", sz * 8);
    cpu_exception(0x30, ipc);
    return false;
}
#define LDX(dst, addr, sz, conv) do { u32 a_ = (addr); if (!aligned(a_, sz, ipc)) return; dst = conv mem_r(a_, sz); } while (0)
#define STX(addr, val, sz) do { u32 a_ = (addr); if (!aligned(a_, sz, ipc)) return; mem_w(a_, val, sz); } while (0)

static void rie(u32 ipc, u32 w, int len) {
    char t[80]; (void)t;
    cpu.pc = ipc;
    anomaly(AN_RIE, ipc, "undefined encoding %0*X", len * 2, w);
    cpu_exception(0x20, ipc);
}
static s64 acc48(s64 v) { return (s64)((u64)v << 8) >> 8; }

static void branch(u32 t, u32 ipc) {
    t &= ~3u;
    if (t == (ipc & ~3u) && !(cpu.psw & PSW_IE)) {
        cpu.pc = ipc; anomaly(AN_SELFJUMP, t, "branch to itself with interrupts off");
        halted = true; halt_why = "self-loop with interrupts disabled (waits for watchdog reset)";
    }
    cpu.pc = t;
}

static void exec16(u16 w, u32 ipc) {
    int o1 = w >> 12 & 7, d = w >> 8 & 15, o2 = w >> 4 & 15, s = w & 15;
    if (!ok16(w)) { rie(ipc, w, 2); return; }
    cpu.pc = ipc + 2;
    u32 a, b; u64 t;
    switch (o1) {
    case 0:
        a = R(d); b = R(s);
        switch (o2) {
        case 0: { s64 r = (s64)(s32)a - (s32)b; R(d) = (u32)r; setc(r != (s32)r); break; }
        case 1: t = (u64)a - b - (cpu.psw & 1); R(d) = (u32)t; setc(t >> 32 & 1); break;
        case 2: R(d) = a - b; break;
        case 3: R(d) = -b; break;
        case 4: setc((s32)a < (s32)b); break;
        case 5: setc(a < b); break;
        case 7: setc(b == 0); break;
        case 8: { s64 r = (s64)(s32)a + (s32)b; R(d) = (u32)r; setc(r != (s32)r); break; }
        case 9: t = (u64)a + b + (cpu.psw & 1); R(d) = (u32)t; setc(t >> 32 & 1); break;
        case 10: R(d) = a + b; break;
        case 11: R(d) = ~b; break;
        case 12: R(d) = a & b; break;
        case 13: R(d) = a ^ b; break;
        case 14: R(d) = a | b; break;
        case 15: setc(b >> (7 - d) & 1); break;
        }
        return;
    case 1:
        switch (o2) {
        case 0: R(d) >>= R(s) & 31; return;
        case 2: R(d) = (s32)R(d) >> (R(s) & 31); return;
        case 4: R(d) <<= R(s) & 31; return;
        case 6: R(d) *= R(s); return;
        case 8: R(d) = R(s); return;
        case 9: R(d) = get_cr(s); return;
        case 10: set_cr(d, R(s)); return;
        case 12: a = R(s); if (d == 14) R(14) = (ipc & ~3u) + 4; branch(a, ipc); return;
        case 13: { u32 p = cpu.psw, n = p & (PSW_BSM | PSW_BIE | PSW_BC);
                   if (p & PSW_BSM) n |= PSW_SM; if (p & PSW_BIE) n |= PSW_IE; if (p & PSW_BC) n |= PSW_C;
                   set_psw(n); cpu.pc = cpu.bpc & ~3u; return; }
        case 15: cpu.pc = ipc; anomaly(AN_TRAP, s, "TRAP #%d", s);
                 cpu_exception(0x40 + 4 * s, (ipc & ~3u) + 4); return;
        }
        return;
    case 2:
        switch (o2) {
        case 0: mem_w(R(s), R(d), 1); return;
        case 2: STX(R(s), R(d), 2); return;
        case 3: STX(R(s), R(d), 2); R(s) += 2; return;
        case 4: case 5: STX(R(s), R(d), 4); return;
        case 6: STX(R(s) + 4, R(d), 4); R(s) += 4; return;
        case 7: STX(R(s) - 4, R(d), 4); R(s) -= 4; return;
        case 8: R(d) = (s8)mem_r(R(s), 1); return;
        case 9: R(d) = mem_r(R(s), 1); return;
        case 10: LDX(R(d), R(s), 2, (s32)(s16)); return;
        case 11: LDX(R(d), R(s), 2, ); return;
        case 12: case 13: LDX(R(d), R(s), 4, ); return;
        case 14: a = R(s); LDX(b, a, 4, ); R(s) = a + 4; R(d) = b; return;
        }
        return;
    case 3: {
        s64 x = (s32)R(d), y = (s32)R(s), p = 0;
        switch (o2 & 3) {
        case 0: p = (s64)((u64)((x >> 16) * (y >> 16)) << 16); break;
        case 1: p = (s64)((u64)((s64)(s16)x * (s16)y) << 16); break;
        case 2: p = x * (y >> 16); break;
        case 3: p = x * (s16)y; break;
        }
        cpu.acc = acc48((o2 & 4 ? (s64)cpu.acc : 0) + p);
        return; }
    case 4: R(d) += (s8)w; return;
    case 5: {
        int k = w & 31;
        switch (o2 >> 1) {
        case 0: R(d) >>= k; return;
        case 1: R(d) = (s32)R(d) >> k; return;
        case 2: R(d) <<= k; return;
        }
        if (o2 == 15) { R(d) = s == 0 ? (u32)(cpu.acc >> 32) : s == 1 ? (u32)cpu.acc : (u32)(cpu.acc >> 16); return; }
        if (o2 == 7) { if (s == 0) cpu.acc = acc48((s64)((u64)R(d) << 32 | (u32)cpu.acc));
                       else cpu.acc = (cpu.acc & 0xFFFFFFFF00000000ull) | R(d); return; }
        s64 v = (s64)((u64)cpu.acc << 1);
        if (o2 == 9) { v += 0x8000; if (v > 0x00007FFFFFFF0000ll) v = 0x00007FFFFFFF0000ll;
            else if (v < (s64)0xFFFF800000000000ull) v = (s64)0xFFFF800000000000ull; else v &= ~0xFFFFll; }
        else { v += 0x80000000ll; if (v > 0x00007FFF00000000ll) v = 0x00007FFF00000000ll;
            else if (v < (s64)0xFFFF800000000000ull) v = (s64)0xFFFF800000000000ull; else v &= ~0xFFFFFFFFll; }
        cpu.acc = v; return; }
    case 6: R(d) = (s8)w; return;
    case 7: {
        u32 tgt = (ipc & ~3u) + ((s32)(s8)w << 2);
        switch (d) {
        case 0: return;
        case 1: set_psw(cpu.psw | (w & 0xFF)); return;
        case 2: set_psw(cpu.psw & ~(u32)(w & 0xFF)); return;
        case 12: if (cpu.psw & 1) branch(tgt, ipc); return;
        case 13: if (!(cpu.psw & 1)) branch(tgt, ipc); return;
        case 14: R(14) = (ipc & ~3u) + 4; branch(tgt, ipc); return;
        case 15: branch(tgt, ipc); return;
        }
        return; }
    }
}

static inline float f_(u32 v) { float f; memcpy(&f, &v, 4); return f; }
static inline u32 u_(float f) { u32 v; memcpy(&v, &f, 4); return v; }

static void exec32(u32 w, u32 ipc) {
    int o1 = w >> 28, d = w >> 24 & 15, o2 = w >> 20 & 15, s = w >> 16 & 15;
    u32 i = w & 0xFFFF, a, b; s32 si = sx16(i);
    if (!valid32(w)) { rie(ipc, w, 4); return; }
    cpu.pc = ipc + 4;
    switch (o1) {
    case 8:
        switch (o2) {
        case 4: setc((s32)R(s) < si); return;
        case 5: setc(R(s) < (u32)si); return;
        case 8: { s64 r = (s64)(s32)R(s) + si; R(d) = (u32)r; setc(r != (s32)r); return; }
        case 10: R(d) = R(s) + si; return;
        case 12: R(d) = R(s) & i; return;
        case 13: R(d) = R(s) ^ i; return;
        case 14: R(d) = R(s) | i; return;
        }
        return;
    case 9:
        a = R(d); b = R(s);
        switch (o2) {
        case 0: if (b) R(d) = (a == 0x80000000u && b == ~0u) ? a : (u32)((s32)a / (s32)b); return;
        case 1: if (b) R(d) = a / b; return;
        case 2: if (b) R(d) = (b == ~0u) ? 0 : (u32)((s32)a % (s32)b); return;
        case 3: if (b) R(d) = a % b; return;
        case 8: R(d) = b >> (i & 31); return;
        case 10: R(d) = (s32)b >> (i & 31); return;
        case 12: R(d) = b << (i & 31); return;
        case 15: R(d) = si; return;
        }
        return;
    case 10:
        a = R(s) + si;
        switch (o2) {
        case 0: mem_w(a, R(d), 1); return;
        case 2: STX(a, R(d), 2); return;
        case 4: STX(a, R(d), 4); return;
        case 6: mem_w(a, mem_r(a, 1) | 1u << (7 - d), 1); return;
        case 7: mem_w(a, mem_r(a, 1) & ~(1u << (7 - d)), 1); return;
        case 8: R(d) = (s8)mem_r(a, 1); return;
        case 9: R(d) = mem_r(a, 1); return;
        case 10: LDX(R(d), a, 2, (s32)(s16)); return;
        case 11: LDX(R(d), a, 2, ); return;
        case 12: LDX(R(d), a, 4, ); return;
        }
        return;
    case 11: {
        bool t = false; s32 v = R(s);
        switch (o2) {
        case 0: t = R(d) == R(s); break; case 1: t = R(d) != R(s); break;
        case 8: t = v == 0; break; case 9: t = v != 0; break; case 10: t = v < 0; break;
        case 11: t = v >= 0; break; case 12: t = v <= 0; break; case 13: t = v > 0; break;
        }
        if (t) branch(ipc + (si << 2), ipc);
        return; }
    case 13: {
        if (o2 == 12) { R(d) = i << 16; return; }
        int fd = i >> 8 & 15; float x = f_(R(d)), y = f_(R(s));
        switch (i & 0xF0FF) {
        case 0x0000: R(fd) = u_(x + y); return; case 0x0040: R(fd) = u_(x - y); return;
        case 0x1000: R(fd) = u_(x * y); return; case 0x2000: R(fd) = u_(x / y); return;
        case 0x3000: R(fd) = u_(f_(R(fd)) + x * y); return; case 0x3040: R(fd) = u_(f_(R(fd)) - x * y); return;
        case 0x4000: R(fd) = u_((float)(s32)R(d)); return; case 0x4040: R(fd) = u_((float)R(d)); return;
        case 0x4080: R(fd) = (s32)x; return; case 0x40C0: R(fd) = (s16)x; return;
        case 0x00C0: case 0x00D0: R(fd) = x == y ? 0 : x < y ? 0x80000000u : x > y ? 1 : 0x7FFFFFFFu; return;
        }
        return; }
    case 14: R(d) = w & 0xFFFFFF; return;
    case 15: {
        u32 tgt = ipc + ((s32)(w << 8) >> 6);
        if (d == 12 && !(cpu.psw & 1)) return;
        if (d == 13 && (cpu.psw & 1)) return;
        if (d == 14) R(14) = ipc + 4;
        branch(tgt, ipc);
        return; }
    }
}

void cpu_step(void) {
    u32 pc = cpu.pc, w;
    if (pc < FLASH_SIZE) w = be(flash + (pc & ~3u), 4);
    else if (pc - RAM_BASE < ram_size) w = be(ram + ((pc & ~3u) - RAM_BASE), 4);
    else { anomaly(AN_EXEC, pc, "PC left flash and RAM"); halted = true; halt_why = "PC outside flash/RAM"; return; }
    cpu.icount++;
    if (!(pc & 2)) {
        if (w >> 31) exec32(w, pc); else exec16(w >> 16, pc);
    } else {
        u16 h = w;
        if ((h & 0x8000) && h != 0xF000) {
            anomaly(AN_PARALLEL, pc, "second half-word %04X has MSB=1 and is not NOP (32-bit insn on a misaligned address?)", h);
            if (strict_parallel) { cpu_exception(0x20, pc); return; }
        }
        exec16(h & 0x7FFF, pc);
    }
}

/* ---------------- disassembler ---------------- */
int disasm(u32 pc, char *o, size_t n) {
    static const char *rn[16] = {"R0","R1","R2","R3","R4","R5","R6","R7","R8","R9","R10","R11","R12","R13","LR","SP"};
    static const char *cr[16] = {"PSW","CBR","SPI","SPU","CR4","CR5","BPC","FPSR","?","?","?","?","?","?","?","?"};
    static const char *c0[16] = {"SUBV","SUBX","SUB","NEG","CMP","CMPU","?","CMPZ","ADDV","ADDX","ADD","NOT","AND","XOR","OR","BTST"};
    u32 w = mem_r(pc & ~3u, 4); int len; bool ok = insn_valid(pc, &len);
    if (len == 4) {
        int o1 = w >> 28, d = w >> 24 & 15, o2 = w >> 20 & 15, s = w >> 16 & 15; u32 i = w & 0xFFFF; s32 si = (s16)i;
        if (!ok) { snprintf(o, n, ".word %08X  <<UNDEFINED>>", w); return 4; }
        switch (o1) {
        case 8: { static const char *m[16] = {[4]="CMPI",[5]="CMPUI",[8]="ADDV3",[10]="ADD3",[12]="AND3",[13]="XOR3",[14]="OR3"};
            if (o2 < 6) snprintf(o, n, "%s %s, #%d", m[o2], rn[s], si);
            else if (o2 < 12) snprintf(o, n, "%s %s, %s, #%d", m[o2], rn[d], rn[s], si);
            else snprintf(o, n, "%s %s, %s, #0x%X", m[o2], rn[d], rn[s], i); break; }
        case 9: { static const char *m[16] = {"DIV","DIVU","REM","REMU",[8]="SRL3",[10]="SRA3",[12]="SLL3"};
            if (o2 == 15) snprintf(o, n, "LDI %s, #%d", rn[d], si);
            else if (o2 < 4) snprintf(o, n, "%s %s, %s", m[o2], rn[d], rn[s]);
            else snprintf(o, n, "%s %s, %s, #%d", m[o2], rn[d], rn[s], i & 31); break; }
        case 10: { static const char *m[16] = {"STB",0,"STH",0,"ST",0,"BSET","BCLR","LDB","LDUB","LDH","LDUH","LD"};
            if (o2 == 6 || o2 == 7) snprintf(o, n, "%s #%d, @(%d,%s)", m[o2], d, si, rn[s]);
            else snprintf(o, n, "%s %s, @(%d,%s)", m[o2], rn[d], si, rn[s]); break; }
        case 11: { static const char *m[16] = {"BEQ","BNE",[8]="BEQZ","BNEZ","BLTZ","BGEZ","BLEZ","BGTZ"};
            if (o2 < 2) snprintf(o, n, "%s %s, %s, %05X", m[o2], rn[d], rn[s], pc + (si << 2));
            else snprintf(o, n, "%s %s, %05X", m[o2], rn[s], pc + (si << 2)); break; }
        case 13: if (o2 == 12) snprintf(o, n, "SETH %s, #0x%X", rn[d], i); else snprintf(o, n, "FPU %08X", w); break;
        case 14: snprintf(o, n, "LD24 %s, #0x%06X", rn[d], w & 0xFFFFFF); break;
        case 15: { static const char *m[4] = {"BC","BNC","BL","BRA"};
            snprintf(o, n, "%s.L %05X", m[d - 12], pc + ((s32)(w << 8) >> 6)); break; }
        }
        return 4;
    }
    u16 h = pc & 2 ? w & 0xFFFF : w >> 16; const char *par = (h & 0x8000) ? "|| " : ""; h &= 0x7FFF;
    int o1 = h >> 12, d = h >> 8 & 15, o2 = h >> 4 & 15, s = h & 15; char t[96] = "";
    if (!ok) { snprintf(o, n, "%s.half %04X  <<UNDEFINED>>", par, h); return 2; }
    switch (o1) {
    case 0: if (o2 == 7) snprintf(t, 96, "CMPZ %s", rn[s]); else if (o2 == 15) snprintf(t, 96, "BTST #%d, %s", d, rn[s]);
            else snprintf(t, 96, "%s %s, %s", c0[o2], rn[d], rn[s]); break;
    case 1: { static const char *m[16] = {"SRL",0,"SRA",0,"SLL",0,"MUL",0,"MV"};
        if (o2 == 9) snprintf(t, 96, "MVFC %s, %s", rn[d], cr[s]); else if (o2 == 10) snprintf(t, 96, "MVTC %s, %s", rn[s], cr[d]);
        else if (o2 == 12) snprintf(t, 96, h == 0x1FCE ? "RET" : "%s %s", d == 14 ? "JL" : "JMP", rn[s]);
        else if (o2 == 13) snprintf(t, 96, "RTE"); else if (o2 == 15) snprintf(t, 96, "TRAP #%d", s);
        else snprintf(t, 96, "%s %s, %s", m[o2], rn[d], rn[s]); break; }
    case 2: { static const char *m[16] = {"STB %s, @%s","?","STH %s, @%s","STH %s, @%s+","ST %s, @%s","UNLOCK %s, @%s","ST %s, @+%s",
              "ST %s, @-%s","LDB %s, @%s","LDUB %s, @%s","LDH %s, @%s","LDUH %s, @%s","LD %s, @%s","LOCK %s, @%s","LD %s, @%s+","?"};
        snprintf(t, 96, m[o2], rn[d], rn[s]); break; }
    case 3: { static const char *m[8] = {"MULHI","MULLO","MULWHI","MULWLO","MACHI","MACLO","MACWHI","MACWLO"};
        snprintf(t, 96, "%s %s, %s", m[o2], rn[d], rn[s]); break; }
    case 4: snprintf(t, 96, "ADDI %s, #%d", rn[d], (s8)h); break;
    case 5: { static const char *m[3] = {"SRLI","SRAI","SLLI"};
        if (o2 < 6) snprintf(t, 96, "%s %s, #%d", m[o2 >> 1], rn[d], h & 31);
        else if (o2 == 15) snprintf(t, 96, "MVFAC%s %s", s == 0 ? "HI" : s == 1 ? "LO" : "MI", rn[d]);
        else if (o2 == 7) snprintf(t, 96, "MVTAC%s %s", s ? "LO" : "HI", rn[d]); else snprintf(t, 96, o2 == 8 ? "RACH" : "RAC"); break; }
    case 6: snprintf(t, 96, "LDI %s, #%d", rn[d], (s8)h); break;
    case 7: { u32 g = (pc & ~3u) + ((s32)(s8)h << 2);
        if (d == 0) snprintf(t, 96, "NOP"); else if (d == 1) snprintf(t, 96, "SETPSW #0x%X", h & 255);
        else if (d == 2) snprintf(t, 96, "CLRPSW #0x%X", h & 255);
        else { static const char *m[4] = {"BC","BNC","BL","BRA"}; snprintf(t, 96, "%s.S %05X", m[d - 12], g); } break; }
    }
    snprintf(o, n, "%s%s", par, t);
    return 2;
}
