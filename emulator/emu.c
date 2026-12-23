/* ECU 4B44307106 emulator - command line front end.
 *   emu run  ROM [--ms N] [--wdt MS] [--poke ADDR=VAL[:SZ]] [--hold ADDR=VAL[:SZ]] [--watch PC] [--tail N] [--sio] [--ports] [--prof]
 *              [--adc UNIT.CH=0..1023] [--port N=LEVEL] [--send CH@MS:HEX] [--can MS:ID:HEX] [--ram-out FILE]
 *   emu serve ROM [options of run]   keep running in real time; CAN frames in on stdin ("7E0 0201000000000000"), out on stdout
 *                                      also "H ADDR=VAL:SZ" holds a RAM value, "P ADDR=0:SZ" prints one
 *   emu pred ROM                      unit-test the 48 condition predicates the way 0x30FBC calls them
 *   emu cond ROM BITMAP_ADDR          run the real evaluator 0x30FBC on one bitmap
 *   emu cov  ROM MS                   print the flash words executed in the first MS milliseconds
 *   emu dis  ROM ADDR LEN
 */
#include "board.h"
#include <stdlib.h>
#include <string.h>
#include <poll.h>
#include <time.h>
#include <unistd.h>

#define RET_MAGIC 0x7FF00u      /* inside the 0xFF padding; a call returns here */
static u32 num(const char *s) { return (u32)strtoul(s, 0, 0); }

typedef struct { u32 a, v; int sz; } Poke;
static Poke holds[128]; static int nhold;
static Poke parse_poke(const char *s) {
    Poke p = {0, 0, 1}; char *e; p.a = strtoul(s, &e, 0);
    if (*e == '=') p.v = strtoul(e + 1, &e, 0);
    if (*e == ':') p.sz = atoi(e + 1);
    return p;
}

#define TRACE 4096
static u32 trace_pc[TRACE]; static u64 trace_n;
static u32 prof[FLASH_SIZE / 2];

static bool step_all(void) {
    trace_pc[trace_n++ & (TRACE - 1)] = cpu.pc;
    if (cpu.pc < FLASH_SIZE) prof[cpu.pc >> 1]++;
    cpu_step();
    if (cpu.pc == 0x4090 && cpu.icount > 1000) board.soft_restarts++;
    if (!(cpu.icount & (TICK_INSNS - 1))) {
        for (int i = 0; i < nhold; i++) mem_w(holds[i].a, holds[i].v, holds[i].sz);
        board_tick();
    }
    return !halted;
}
static void print_state(void) {
    printf("    PC=%05X PSW=%04X BPC=%05X SPI=%06X SPU=%06X\n", cpu.pc, cpu.psw, cpu.bpc, cpu.spi, cpu.spu);
    for (int i = 0; i < 16; i++) printf("    R%-2d=%08X%s", i, cpu.r[i], (i & 3) == 3 ? "\n" : "");
}
static void print_tail(int n) {
    char b[128]; if ((u64)n > trace_n) n = trace_n;
    for (u64 i = trace_n - n; i < trace_n; i++) { u32 p = trace_pc[i & (TRACE - 1)]; disasm(p, b, sizeof b); printf("    %05X  %s\n", p, b); }
}
/* stored-DTC bit array 0x8041A8, LSB first, index -> P-code table 0x7D234 (reader: 0x42C40) */
static void print_dtc(void) {
    printf("  stored_dtc:");
    for (int i = 0; i < 480; i++) if (mem_r(0x8041A8 + 4 * (i >> 5), 4) >> (i & 31) & 1) printf(" P%04X(#%d)", mem_r(0x7D234 + 2 * i, 2), i);
    puts("");
}
static struct { int id, n; double ms; u8 d[8]; } canmsg[512]; static int ncan;
static struct { int id, n, cnt; double every, next; u8 d[8]; } canloop[8]; static int nloop;   /* cnt = byte used as a running counter */
static struct { int ch, n; double ms; u8 d[256]; } hostmsg[16]; static int nhost;
static int total_faults(void) { u64 f = 0; for (int i = 0; i < AN_COUNT; i++) f += cpu.an[i]; return f > 1000000 ? 1000000 : (int)f; }

/* ---- serve: a live CAN bus on stdin and stdout, for testing a logger ---- */
static double now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static bool serve_poll(void) {                         /* called every 0.5 ms of ECU time; false = stdin closed */
    static char b[4096]; static int n; static double t0; static u64 i0;
    struct pollfd p = { 0, POLLIN, 0 };
    if (poll(&p, 1, 0) > 0) {
        int k = read(0, b + n, sizeof b - 1 - n); if (k <= 0) return false;
        n += k; b[n] = 0;
        for (char *e; (e = strchr(b, '\n')); ) {
            unsigned id, x; int off = 0, m = 0; u8 d[8]; *e = 0;
            if (*b == 'H') { Poke h = parse_poke(b + 2); int i = 0; while (i < nhold && holds[i].a != h.a) i++; if (i < 128) { holds[i] = h; if (i == nhold) nhold++; } }
            else if (*b == 'P') { Poke h = parse_poke(b + 2); printf("[peek] %06X = %u\n", h.a, mem_r(h.a, h.sz)); }
            else             if (sscanf(b, "%x %n", &id, &off) >= 1) { for (char *h = b + off; m < 8 && sscanf(h, "%2x", &x) == 1; h += 2) { d[m++] = x; if (!h[1]) break; } can_host_send(id, d, m); }
            n -= e + 1 - b; memmove(b, e + 1, n + 1);
        }
        if (n == sizeof b - 1) n = 0;
    }
    double t = now_ms(); if (!t0) t0 = t, i0 = cpu.icount;
    double ahead = (cpu.icount - i0) / (CPU_MHZ * 1e3) - (t - t0);
    if (ahead > 1) usleep(ahead * 1000); else if (ahead < -50) t0 = t, i0 = cpu.icount;      /* never faster than the real ECU */
    return true;
}

/* ---- predicates ---- */
typedef struct { bool ok; u32 ret; const char *why; int an; u64 n; } CallRes;
static CallRes call_fn(u32 addr, u32 r0, u32 max) {
    CallRes c = { false, 0, "ok", 0, 0 };
    u32 save[16];
    cpu_reset(); halted = false; memset(cpu.an, 0, sizeof cpu.an);
    for (int i = 0; i < 16; i++) cpu.r[i] = 0x11110000u * 0 + 0x804000u + 4 * i;   /* harmless RAM pointers */
    cpu.r[0] = r0; cpu.r[14] = RET_MAGIC; cpu.r[15] = 0x80C000; cpu.pc = addr;
    memcpy(save, cpu.r, sizeof save);
    u64 i0 = cpu.icount;
    while (cpu.pc != RET_MAGIC && !halted && cpu.icount - i0 < max && !cpu.an[AN_RIE]) {
        trace_pc[trace_n++ & (TRACE - 1)] = cpu.pc; cpu_step();
    }
    c.n = cpu.icount - i0; c.ret = cpu.r[0]; c.an = total_faults();
    if (cpu.an[AN_RIE]) c.why = "undefined instruction -> RIE -> handler is a bare RTE -> endless loop";
    else if (halted) c.why = halt_why;
    else if (cpu.pc != RET_MAGIC) c.why = "never returns to the caller";
    else {
        for (int i = 8; i < 14; i++) if (cpu.r[i] != save[i]) { c.why = "corrupts callee-saved register"; return c; }
        if (cpu.r[15] != save[15]) { c.why = "corrupts the stack pointer"; return c; }
        if (c.an) { c.why = "illegal access or encoding"; return c; }
        c.ok = true;
    }
    return c;
}
static int cmd_pred(void) {
    int bad = 0; an_limit = 0;
    for (int id = 0; id < 48; id++) {
        u32 f = mem_r(0x7BF24 + 4 * id, 4);
        /* RAM all zero, then all ones: a predicate is a pure read, so RAM must not change */
        CallRes a, b; const char *side = "";
        memset(ram, 0, ram_size); a = call_fn(f, 0, 5000);
        for (u32 i = 0; i < 0x7C00; i++) if (ram[i]) { side = " WRITES-RAM"; break; }
        memset(ram, 0xFF, ram_size); b = call_fn(f, 0, 5000);
        bool ok = a.ok && b.ok && !*side; bad += !ok;
        printf("PRED %02d %05X zero=%08X ones=%08X %s%s%s\n", id, f, a.ret, b.ret, ok ? "OK" : "BAD ", ok ? "" : (a.ok ? b.why : a.why), side);
    }
    printf("PRED_BAD %d\n", bad);
    return bad ? 2 : 0;
}

int main(int argc, char **argv) {
    if (argc < 3) { puts("usage: emu run|serve|pred|cond|cov|dis ROM ..."); return 1; }
    const char *cmd = argv[1];
    FILE *f = fopen(argv[2], "rb");
    if (!f || fread(flash, 1, FLASH_SIZE, f) != FLASH_SIZE) { printf("cannot read 512 KB from %s\n", argv[2]); return 1; }
    fclose(f);
    for (int i = 0; i < 32; i++) adc[i >> 4][i & 15] = 0x200;
    memset(port_in, 0, sizeof port_in); port_in[2] = 0x10;      /* ignition on */
    int ms = 1000, tail = 0, wdt = 200; bool do_prof = false; u32 watch[32]; int nwatch = 0; u64 whit[32] = {0};
    Poke pk[64], peek[64]; int npk = 0, npeek = 0; const char *ramout = NULL, *covout = NULL, *eeout = NULL;
    for (int i = 3; i < argc; i++) {
        char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : "";
        if (!strcmp(a, "--ms")) ms = num(v), i++;
        else if (!strcmp(a, "--wdt")) wdt = num(v), i++;
        else if (!strcmp(a, "--tail")) tail = num(v), i++;
        else if (!strcmp(a, "--anomalies")) an_limit = num(v), i++;
        else if (!strcmp(a, "--strict")) strict_parallel = true;
        else if (!strcmp(a, "--sio")) trace_sio = true;
        else if (!strcmp(a, "--engine")) {               /* RPM[:START_MS[:RAMP_MS]] */
            engine_start_ms = 1000; sscanf(v, "%lf:%lf:%lf", &engine_rpm, &engine_start_ms, &engine_ramp_ms); i++; }
        else if (!strcmp(a, "--cam")) sscanf(v, "%lf:%lf", &cam_deg[0], &cam_deg[1]), i++;   /* degrees after the wheel start */
        else if (!strcmp(a, "--crank-reverse")) crank_reverse = true;
        else if (!strcmp(a, "--speed")) speed_hz = atof(v), i++;
        else if (!strcmp(a, "--peek") && npeek < 64) peek[npeek++] = parse_poke(v), i++;
        else if (!strcmp(a, "--ports")) trace_ports = true;
        else if (!strcmp(a, "--prof")) do_prof = true;
        else if (!strcmp(a, "--ram-out")) ramout = v, i++;
        else if (!strcmp(a, "--cov-out")) covout = v, i++;
        else if (!strcmp(a, "--watch") && nwatch < 32) watch[nwatch++] = num(v), i++;
        else if (!strcmp(a, "--poke") && npk < 64) pk[npk++] = parse_poke(v), i++;
        else if (!strcmp(a, "--hold") && nhold < 128) holds[nhold++] = parse_poke(v), i++;
        else if (!strcmp(a, "--send") && nhost < 16) {   /* CH@MS:HEX */
            int off = 0; if (sscanf(v, "%d@%lf:%n", &hostmsg[nhost].ch, &hostmsg[nhost].ms, &off) >= 2) {
                unsigned x; for (char *h = v + off; sscanf(h, "%2x", &x) == 1; h += 2) { hostmsg[nhost].d[hostmsg[nhost].n++] = x; if (!h[1]) break; }
                nhost++; }
            i++; }
        else if (!strcmp(a, "--can-every") && nloop < 8) {      /* PERIOD_MS:ID:HEX[:COUNTER_BYTE] */
            int off = 0; canloop[nloop].cnt = -1;
            if (sscanf(v, "%lf:%x:%n", &canloop[nloop].every, (unsigned *)&canloop[nloop].id, &off) >= 2) {
                unsigned x; char *h = v + off; for (; canloop[nloop].n < 8 && sscanf(h, "%2x", &x) == 1 && *h != ':'; h += 2) { canloop[nloop].d[canloop[nloop].n++] = x; if (!h[1]) break; }
                h = strrchr(v + off, ':'); if (h) canloop[nloop].cnt = atoi(h + 1) & 7;
                nloop++; }
            i++; }
        else if (!strcmp(a, "--can") && ncan < 512) {     /* MS:ID:HEX, one frame; also prints what the ECU sends */
            trace_can = true;
            int off = 0; if (sscanf(v, "%lf:%x:%n", &canmsg[ncan].ms, (unsigned *)&canmsg[ncan].id, &off) >= 2) {
                unsigned x; for (char *h = v + off; canmsg[ncan].n < 8 && sscanf(h, "%2x", &x) == 1; h += 2) { canmsg[ncan].d[canmsg[ncan].n++] = x; if (!h[1]) break; }
                ncan++; }
            i++; }
        else if (!strcmp(a, "--eeprom")) {               /* 512 bytes, big endian words */
            u8 b[512]; FILE *g = fopen(v, "rb"); if (!g || fread(b, 1, 512, g) != 512) { printf("cannot read 512 bytes from %s\n", v); return 1; }
            fclose(g); for (int k = 0; k < 256; k++) eeprom[k] = b[2 * k] << 8 | b[2 * k + 1];
            eeprom_on = true; i++; }
        else if (!strcmp(a, "--eeprom-out")) eeout = v, i++;
        else if (!strcmp(a, "--port")) { int p, x; if (sscanf(v, "%d=%i", &p, &x) == 2) port_in[p & 31] = x; i++; }
        else if (!strcmp(a, "--adc")) { int u, c, x; if (sscanf(v, "%d.%d=%d", &u, &c, &x) == 3) adc[u & 1][c & 15] = x; i++; }
    }
    if (!strcmp(cmd, "dis")) {
        u32 a = num(argv[3]), e = a + num(argv[4]); char b[128];
        while (a < e) { int l = disasm(a, b, sizeof b); printf(l == 4 ? "%05X  %08X  %s\n" : "%05X  %04X      %s\n", a, mem_r(a, l), b); a += l; }
        return 0;
    }
    if (!strcmp(cmd, "pred")) return cmd_pred();
    if (!strcmp(cmd, "cond")) {
        an_limit = 6; memset(ram, 0, ram_size);
        for (int i = 0; i < npk; i++) mem_w(pk[i].a, pk[i].v, pk[i].sz);
        CallRes c = call_fn(0x30FBC, num(argv[3]), 20000);
        printf("COND %s ret=%u insns=%llu %s\n", argv[3], c.ret, (unsigned long long)c.n, c.ok ? "OK" : c.why);
        if (tail) print_tail(tail);
        return c.ok ? 0 : 2;
    }
    bool cov = !strcmp(cmd, "cov");                 /* cov ROM MS: addresses of executed words */
    if (cov) { ms = num(argv[3]); an_limit = 0; }
    bool serve = !strcmp(cmd, "serve");
    if (serve) { trace_can = true; an_limit = 0; setvbuf(stdout, NULL, _IOLBF, 0); }
    else if (!cov && strcmp(cmd, "run")) return 1;

    board.wdt_timeout = (u64)wdt * CPU_MHZ * 1000;
    board_reset(); cpu.pc = 0;
    for (int i = 0; i < npk; i++) mem_w(pk[i].a, pk[i].v, pk[i].sz);
    u64 end = (u64)ms * CPU_MHZ * 1000;
    u64 first_main = 0;
    u64 next_poll = 0;
    while (serve || cpu.icount < end) {
        if (serve && cpu.icount >= next_poll) { next_poll = cpu.icount + CPU_MHZ * 500; if (!serve_poll()) break; }
        if (nwatch) for (int i = 0; i < nwatch; i++) if (cpu.pc == watch[i] && !whit[i]++)
            printf("[watch] %05X first hit at %.3f ms lr=%05X\n", watch[i], cpu.icount / (CPU_MHZ * 1e3), cpu.r[14]);
        if (nhost && !(cpu.icount & 1023)) for (int i = 0; i < nhost; i++)
            if (hostmsg[i].n && cpu.icount >= hostmsg[i].ms * CPU_MHZ * 1e3) { sio_host_send(hostmsg[i].ch, hostmsg[i].d, hostmsg[i].n); hostmsg[i].n = 0; }
        if (ncan && !(cpu.icount & 1023)) for (int i = 0; i < ncan; i++)
            if (canmsg[i].n && cpu.icount >= canmsg[i].ms * CPU_MHZ * 1e3) { can_host_send(canmsg[i].id, canmsg[i].d, canmsg[i].n); canmsg[i].n = 0; }
        if (nloop && !(cpu.icount & 1023)) for (int i = 0; i < nloop; i++)
            if (cpu.icount >= canloop[i].next * CPU_MHZ * 1e3) {
                canloop[i].next += canloop[i].every; if (canloop[i].cnt >= 0) canloop[i].d[canloop[i].cnt]++;
                can_host_send(canloop[i].id, canloop[i].d, canloop[i].n); }
        if (!first_main && cpu.pc == 0x6D8C) first_main = cpu.icount;
        if (!step_all()) break;
    }
    if (cov) { for (u32 i = 0; i < FLASH_SIZE / 2; i += 2) if (prof[i] | prof[i + 1]) printf("%X\n", i * 2); return 0; }
    double t = cpu.icount / (CPU_MHZ * 1e3);
    printf("RESULT %s t=%.2fms insns=%llu\n", halted ? "HALTED" : "RUNNING", t, (unsigned long long)cpu.icount);
    if (halted) printf("  why: %s\n", halt_why);
    printf("  main_loop_reached=%.3fms main_loop_count=%u soft_restarts=%llu\n", first_main / (CPU_MHZ * 1e3), mem_r(0x804040, 4), (unsigned long long)board.soft_restarts);
    printf("  watchdog toggles=%llu max_gap=%.3fms\n", (unsigned long long)board.wdt_toggles, board.wdt_max_gap / (CPU_MHZ * 1e3));
    printf("  irqs:"); for (int i = 0; i < 32; i++) if (board.irqs[i]) printf(" [%X]=%llu", 0x94 + 4 * i, (unsigned long long)board.irqs[i]);
    printf("\n  sio_tx:"); for (int i = 0; i < 6; i++) printf(" %llu", (unsigned long long)board.sio_tx[i]);
    puts("");
    { u8 k[512]; int n = sio_host_recv(0, k, sizeof k); printf("  kline_tx:"); for (int i = 0; i < n; i++) printf(" %02X", k[i]); puts(""); }
    printf("  can: tx=%llu rx=%llu\n", (unsigned long long)board.can_tx, (unsigned long long)board.can_rx);
    print_dtc();
    printf("  anomalies:"); for (int i = 0; i < AN_COUNT; i++) if (cpu.an[i]) printf(" %s=%llu", an_name[i], (unsigned long long)cpu.an[i]);
    puts("");
    for (int i = 0; i < nwatch; i++) printf("  watch %05X hits=%llu\n", watch[i], (unsigned long long)whit[i]);
    if (tail || halted) { print_state(); print_tail(tail ? tail : 16); }
    if (do_prof) {
        puts("  hot spots:");
        for (int k = 0; k < 20; k++) { u32 b = 0; for (u32 i = 0; i < FLASH_SIZE / 2; i++) if (prof[i] > prof[b]) b = i;
            char d[128]; disasm(b * 2, d, 128); printf("    %05X %10u  %s\n", b * 2, prof[b], d); prof[b] = 0; }
    }
    if (covout) { FILE *o = fopen(covout, "wb"); for (u32 i = 0; i < FLASH_SIZE / 2; i++) fputc(prof[i] ? 1 : 0, o); fclose(o); }
    for (int i = 0; i < npeek; i++) printf("  peek %06X = %u\n", peek[i].a, mem_r(peek[i].a, peek[i].sz));   /* ADDR=0:SIZE */
    if (eeprom_on) printf("  eeprom: writes=%u\n", eeprom_writes);
    if (eeout) { FILE *o = fopen(eeout, "wb"); for (int k = 0; k < 256; k++) { fputc(eeprom[k] >> 8, o); fputc(eeprom[k] & 255, o); } fclose(o); }
    if (ramout) { FILE *o = fopen(ramout, "wb"); fwrite(ram, 1, ram_size, o); fclose(o); }
    return halted || total_faults() ? 2 : 0;
}
