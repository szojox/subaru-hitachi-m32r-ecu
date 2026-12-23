/* Peripheral model: interrupt controller, MJT timers, ADC, SIO, DMA (request/complete only), ports,
 * external watchdog. Register addresses come from the M32R/ECU symbol list; behaviour that the
 * firmware does not depend on is stored as plain memory. */
#include "board.h"
#include <string.h>

Board board;
u16 adc[2][16];
bool trace_sio, trace_ports, trace_can;
static u8 pin_seen[32];
/* level driven on port pins that are configured as outputs in plain port mode; logged when it changes */
static void port_log(void) {
    for (int p = 0; p < 23; p++) {
        u8 v = sfr[0x700 + p] & sfr[0x720 + p];
        if (v != pin_seen[p]) printf("[port] %.4f P%d %02X dir=%02X mode=%02X pc=%05X lr=%05X\n", cpu.icount / (CPU_MHZ * 1e3), p, v, sfr[0x720 + p], sfr[0x740 + p], cpu.pc, cpu.r[14]);
        pin_seen[p] = v;
    }
}
/* serial EEPROM on P15: CS bit 08, CLK 10, DI 20, DO 40; Microwire, 8-bit address, 16-bit words; writing takes no time */
u16 eeprom[256]; bool eeprom_on; u32 eeprom_writes;
static u8 ee_old; static bool ee_wen, ee_do = true; static int ee_n; static u32 ee_sh;
extern u8 port_in[32];
static void ee_poll(void) {
    u8 v = sfr[0x70F] & sfr[0x72F], rise = v & ~ee_old, fall = ee_old & ~v;
    if (rise & 0x08) { ee_n = 0; ee_sh = 0; ee_do = true; }                 /* DO high = ready */
    if ((v & 0x08) && (rise & 0x10)) {
        u32 di = v >> 5 & 1, op = ee_sh >> 8, a = ee_sh & 0xFF;
        if (ee_n < 11) {                                                    /* start bit, 2 bits of opcode, 8 of address */
            if (ee_n || di) { ee_sh = ee_sh << 1 | di; ee_n++; }
            if (ee_n == 11) { op = ee_sh >> 8; a = ee_sh & 0xFF;
                if (op == 6) ee_do = false;                                 /* dummy zero before the data */
                if (op == 4 && a >> 6 == 3) ee_wen = true;
                if (op == 4 && a >> 6 == 0) ee_wen = false; }
        } else if (op == 6) { int k = ee_n++ - 11; ee_do = eeprom[(a + k / 16) & 255] >> (15 - k % 16) & 1; }
        else if (op == 5) { static u16 w; w = w << 1 | di;
            if (++ee_n == 27 && ee_wen) { eeprom[a] = w; eeprom_writes++; } }
    }
    if (fall & 0x08) ee_do = true;
    ee_old = v;
    port_in[15] = (port_in[15] & ~0x40) | (ee_do ? 0x40 : 0);
}
u8 port_in[32];                /* external level on port pins configured as inputs */

static u32 irq_edge;           /* latched single-source requests, by vector index */

static inline u16 g16(u32 o) { return sfr[o] << 8 | sfr[o + 1]; }
static inline void p16(u32 o, u16 v) { sfr[o] = v >> 8; sfr[o + 1] = v; }
static inline u32 g32(u32 o) { return (u32)g16(o) << 16 | g16(o + 2); }
static inline void p32(u32 o, u32 v) { p16(o, v >> 16); p16(o + 2, v); }

/* ---- vectors: index n -> table entry 0x94+4n, control register 0x7E-n ---- */
enum { V_TIN1219 = 2, V_TMS01 = 5, V_TOP89 = 6, V_TOP10 = 7, V_TIO47 = 8, V_TOP05 = 10, V_TOP67 = 11, V_DMA04 = 13,
       V_SIO1R = 14, V_SIO1T, V_SIO0R, V_SIO0T, V_AD0, V_TID0, V_TOU0, V_DMA59 = 21, V_SIO23 = 22, V_TOU12 = 25,
       V_SIO45 = 26, V_AD1 = 27, V_CAN0 = 30 };

static bool nib(u32 o) { return (sfr[o] >> 4) & ~sfr[o] & 15; }           /* status high nibble, mask low */
static u32 pending(void) {
    u32 p = irq_edge;
    if (nib(0x233)) p |= 1u << V_TOP89;
    if (nib(0x232)) p |= 1u << V_TOP67;
    if (nib(0x235)) p |= 1u << V_TIO47;
    if (sfr[0x230] & ~sfr[0x231] & 0x3F) p |= 1u << V_TOP05;
    if (sfr[0x400] & ~sfr[0x401] & 0x1F) p |= 1u << V_DMA04;
    if (sfr[0x408] & ~sfr[0x409] & 0x1F) p |= 1u << V_DMA59;
    if ((sfr[0xBD3] & ~sfr[0xBD2]) || (sfr[0xCD3] & ~sfr[0xCD2])) p |= 1u << V_TOU12;
    if (sfr[0x100] & sfr[0x101] & 0x0F) p |= 1u << V_SIO23;
    if (sfr[0xA00] & sfr[0xA01] & 0xF0) p |= 1u << V_SIO45;
    if (g16(0x100C) & g16(0x1010)) p |= 1u << V_CAN0;
    return p;
}
static int best_irq(void) {
    u32 p = pending(); int best = -1, lvl = 7;
    for (int n = 0; p; n++, p >>= 1) if ((p & 1) && (sfr[0x7E - n] & 7) < lvl) { lvl = sfr[0x7E - n] & 7; best = n; }
    return best >= 0 && lvl < (sfr[4] & 7) ? best : -1;
}

/* ---- SIO ---- */
static const u16 sio_base[6] = { 0x110, 0x120, 0x130, 0x140, 0xA10, 0xA20 };
typedef struct { u8 rx[4096], tx[65536], shift, buf; int rh, rt, th, tt; u64 next_rx, tx_done; bool tx_busy; } Sio;
static Sio sio[6];
void sio_host_send(int ch, const u8 *d, int n) {
    for (int i = 0; i < n; i++) sio[ch].rx[sio[ch].rh++ & 4095] = d[i];
}
int sio_host_recv(int ch, u8 *d, int max) {
    int n = 0; while (n < max && sio[ch].tt != sio[ch].th) d[n++] = sio[ch].tx[sio[ch].tt++ & 65535];
    return n;
}
/* Register block of one channel: +0 TCNT (TSTAT 04, TBE 02, TEN 01), +1 MOD, +2 TXB, +4 RXB,
 * +6 RCNT (RSTAT 40, RFIN 20, REN 10, OVR 08, ERS 01), +7 BAUR. Manual ch. 12.2. */
static u64 sio_byte_insns(u32 b) {          /* 10 bits; BCLK = 20 MHz */
    static const int div[4] = { 1, 8, 32, 256 };
    return 10ull * (CPU_MHZ / 20) * 16 * div[(sfr[b] >> 4) & 3] * (sfr[b + 7] + 1);
}
/* request + mask bits: SIO0..3 in 0x100/0x101 as T0 R0 T1 R1 T2 R2 T3 R3 from the top bit down
 * (0x100 holds only the SIO2/3 half), SIO4/5 in 0xA00/0xA01 as T4 R4 T5 R5 from the top bit */
static void sio_irq(int ch, bool tx) {
    if (ch < 2) {
        if (!(sfr[0x101] & (0x80 >> (2 * ch + !tx)))) return;
        if (ch == 0) irq_edge |= 1u << (tx ? V_SIO0T : V_SIO0R);
        else irq_edge |= 1u << (tx ? V_SIO1T : V_SIO1R);
    } else if (ch < 4) sfr[0x100] |= 0x80 >> (2 * ch + !tx);
    else sfr[0xA00] |= 0x80 >> (2 * (ch - 4) + !tx);
}
static void dma_event(int ch, int cause);
static void sio_tx_empty(int c) {           /* transmit buffer is empty and transmission is enabled */
    static const int dch[4] = { 3, 6, 7, 9 };
    sfr[sio_base[c]] |= 0x02;
    if (c < 4) dma_event(dch[c], 1);
    sio_irq(c, true);
}
static void sio_start(int c) {              /* buffer -> shift register */
    u32 b = sio_base[c];
    sio[c].tx_busy = true; sio[c].tx_done = cpu.icount + sio_byte_insns(b);
    sfr[b] |= 0x04;
    sio_tx_empty(c);
}
static void sio_rx_byte(int c, u8 v) {
    u32 b = sio_base[c];
    if (!(sfr[b + 6] & 0x10)) return;                        /* REN off: byte is lost */
    if (sfr[b + 6] & 0x20) { sfr[b + 6] |= 0x09; return; }   /* overrun */
    p16(b + 4, v); sfr[b + 6] |= 0x20;
    static const int dch[4] = { 4, 3, 5, 8 };
    if (c < 4) dma_event(dch[c], 2);
    sio_irq(c, false);
}
static void sio_poll(void) {
    for (int c = 0; c < 6; c++) {
        Sio *s = &sio[c]; u32 b = sio_base[c];
        if (s->tx_busy && cpu.icount >= s->tx_done) {
            s->tx_busy = false;
            u8 v = s->shift;
            if (!(sfr[b] & 0x02)) { s->shift = s->buf; sio_start(c); }
            else sfr[b] &= ~0x04;
            if (c == 0) { sio_rx_byte(0, v); s->next_rx = cpu.icount + sio_byte_insns(b); }   /* K-line: own bytes echo back */
        }
        if (s->rt != s->rh && !s->tx_busy && cpu.icount >= s->next_rx) {
            sio_rx_byte(c, s->rx[s->rt++ & 4095]);
            s->next_rx = cpu.icount + sio_byte_insns(b);
        }
    }
}
static void sio_write_txb(int c, u8 v) {
    Sio *s = &sio[c]; u32 b = sio_base[c];
    if (!(sfr[b] & 0x01)) return;                            /* TEN off */
    s->tx[s->th++ & 65535] = v; board.sio_tx[c]++;
    if (trace_sio) printf("[sio%d tx %02X] pc=%05X t=%.2fms\n", c, v, cpu.pc, cpu.icount / (CPU_MHZ * 1e3));
    sfr[b] &= ~0x02;
    if (s->tx_busy) s->buf = v; else { s->shift = v; sio_start(c); }
}

/* ---- CAN0: standard IDs, no bus errors, a frame takes 0.25 ms (500 kbit/s). Manual ch. 13.
 * 1000 CNT (RST 01, FRST 10), 1002 STAT (CRS 0100), 100C slot interrupt status, 1010 slot interrupt enable,
 * 1050+n slot control (TR 80, RR 40, TRSTAT 02, TRFIN 01), 1100+16n slot: SID0 SID1 EID0-2 DLC DT0-7 ---- */
static struct { int id, n; u8 d[8]; } canq[64]; static int canh, cant;
static u64 can_tx_done[16], can_next_rx;
#define CAN_FRAME (CPU_MHZ * 250)
void can_host_send(int id, const u8 *d, int n) {
    canq[canh & 63].id = id; canq[canh & 63].n = n; memcpy(canq[canh & 63].d, d, n); canh++;
}
static int can_id(u32 o) { return (sfr[o] & 0x1F) << 6 | (sfr[o + 1] & 0x3F); }
static void can_done(int s) { p16(0x100C, g16(0x100C) | 0x8000 >> s); p16(0x1002, (g16(0x1002) & 0xFFF0) | s); }
static void can_poll(void) {
    if (g16(0x1002) & 0x0100) return;                        /* module in reset */
    for (int s = 0; s < 16; s++) if (can_tx_done[s] && cpu.icount >= can_tx_done[s]) {
        u32 b = 0x1100 + 16 * s; can_tx_done[s] = 0;
        if (trace_can) {
            printf("[can tx] %.3f %03X", cpu.icount / (CPU_MHZ * 1e3), can_id(b));
            for (int i = 0; i < (sfr[b + 5] & 15) && i < 8; i++) printf(" %02X", sfr[b + 6 + i]);
            puts("");
        }
        board.can_tx++;
        sfr[0x1050 + s] = (sfr[0x1050 + s] & ~0x02) | 0x01; can_done(s);
    }
    if (cant == canh || cpu.icount < can_next_rx) return;
    can_next_rx = cpu.icount + CAN_FRAME;
    int id = canq[cant & 63].id;
    for (int s = 0; s < 16; s++) {
        u32 b = 0x1100 + 16 * s, m = s < 14 ? 0x1028 : s == 14 ? 0x1030 : 0x1038;
        if ((sfr[0x1050 + s] & 0xC1) != 0x40 || ((id ^ can_id(b)) & can_id(m))) continue;
        sfr[b] = id >> 6; sfr[b + 1] = id & 0x3F; sfr[b + 5] = canq[cant & 63].n;
        memcpy(sfr + b + 6, canq[cant & 63].d, 8); sfr[0x1050 + s] |= 0x01; board.can_rx++; can_done(s);
        break;
    }
    cant++;
}

/* ---- DMA: +0 CNT (MDSEL 80, TREQF 40, REQSL 30, TENL 08, 8-bit 04, SA inc 02, DA inc 01), +1 TCT (count - 1),
 * +2 SA, +4 DA; addresses are the low 16 bits + 0x800000. Manual ch. 9.2. ---- */
static u32 dma_req; static bool dma_run;
static u32 dma_base(int ch) { return ch < 5 ? 0x410 + 16 * ch : 0x418 + 16 * (ch - 5); }
static void dma_one(int ch) {
    u32 b = dma_base(ch); u8 cnt = sfr[b];
    int sz = (cnt & 0x04) ? 1 : 2;
    u16 sa = g16(b + 2), da = g16(b + 4);
    if (sz == 2) mem_w(0x800000u | (da & ~1u), mem_r(0x800000u | (sa & ~1u), 2), 2);
    else mem_w(0x800000u | da, mem_r(0x800000u | sa, 1), 1);
    bool ring = cnt & 0x80; u16 m = ring ? 32 * sz - 1 : 0xFFFF;
    if (cnt & 0x02) p16(b + 2, (sa & ~m) | ((sa + sz) & m));
    if (cnt & 0x01) p16(b + 4, (da & ~m) | ((da + sz) & m));
    bool last = sfr[b + 1]-- == 0 && !ring;
    if (last) {
        sfr[b] &= ~0x08;
        if (ch < 5) sfr[0x400] |= 1u << ch; else sfr[0x408] |= 1u << (ch - 5);
        if (ch == 0) dma_event(5, 1);
    }
    /* cascades after each transfer: 2->0 (00), 0->1 (11), 1->2 (11), 3->4 (01), 7->5 (00), 5->6, 6->7, 8->9 (11) */
    static const signed char nxt[10] = { 1, 2, 0, 4, -1, 6, 7, 5, 9, -1 }, cause[10] = { 3, 3, 0, 1, 0, 3, 3, 0, 3, 0 };
    if (nxt[ch] >= 0) dma_event(nxt[ch], cause[ch]);
}
static void dma_event(int ch, int cause) {   /* cause = REQSL value that selects this source */
    u8 cnt = sfr[dma_base(ch)];
    if (!(cnt & 0x08) || ((cnt >> 4) & 3) != cause) return;
    dma_req |= 1u << ch;
    if (dma_run) return;                     /* already inside a transfer: the loop below picks it up */
    dma_run = true;
    for (int guard = 0; dma_req && guard < 4096; guard++) {
        int c = __builtin_ctz(dma_req); dma_req &= ~(1u << c);
        if (sfr[dma_base(c)] & 0x08) dma_one(c);
    }
    dma_run = false;
}

/* ---- timers ---- */
static u64 tbase;               /* 10 MHz ticks already accounted */
static u32 frac[4];             /* prescaler remainders: 0..2 = clock bus */
static void down16(u32 ct, u32 rl, u32 n, void (*uf)(int), int id) {
    u32 c = g16(ct);
    while (n > c) { n -= c + 1; c = g16(rl); uf(id); if (n > 70000) n = 0; }
    p16(ct, c - n);
}
static void top_uf(int i) {
    if (i <= 5) sfr[0x230] |= 1u << i;
    else if (i <= 7) sfr[0x232] |= 0x10u << (i - 6);
    else if (i <= 9) sfr[0x233] |= 0x10u << (i - 8);
    else irq_edge |= 1u << V_TOP10;
    if (i <= 5 || i == 10) p16(0x2FE, g16(0x2FE) & ~(1u << i));  /* single-shot outputs stop */
}
static void tou_uf(int i) {
    static const u16 base[3] = { 0x7D0, 0xBD0, 0xCD0 };
    int g = i >> 3, k = i & 7;
    sfr[base[g] + 3] |= 1u << k;
    sfr[base[g] + 0xF] &= ~(1u << k);
}
static u32 tms_f, tml_f;
static void timers(void) {
    u64 now = cpu.icount / (CPU_MHZ / 10);
    u32 d = now - tbase; if (!d) return; tbase = now;
    u32 bus[4] = { 0 };                                        /* clock bus 3 (external) is not modelled */
    for (int k = 0; k < 3; k++) { frac[k] += d; u32 p = sfr[0x202 + k] + 1; bus[k] = frac[k] / p; frac[k] %= p; }
    u16 cen = g16(0x2FE);
    for (int i = 0; i < 11; i++) if (cen >> i & 1)
        down16(0x240 + 16 * i, 0x242 + 16 * i, bus[g16(i < 6 ? 0x29A : i < 8 ? 0x2AA : 0x2EA) & 3], top_uf, i);   /* TOPxxCKS */
    /* TMS free-running 16-bit, 250 kHz; TML 32-bit free-running at 10 MHz */
    tms_f += bus[1]; p16(0x3C0, g16(0x3C0) + bus[1]); p16(0x3D0, g16(0x3D0) + bus[1]);
    tml_f += d; p32(0x3E0, g32(0x3E0) + d); p32(0xFE0, g32(0xFE0) + d);
    static const u16 tb[3] = { 0x790, 0xB90, 0xC90 }, tc[3] = { 0x7DF, 0xBDF, 0xCDF }, tp[3] = { 0x7D0, 0xBD0, 0xCD0 };
    for (int g = 0; g < 3; g++) {
        u8 e = sfr[tc[g]]; if (!e) continue;
        frac[3] = 0; u32 n = d / (sfr[tp[g]] + 1); if (!n) n = 1;
        for (int k = 0; k < 8; k++) if (e >> k & 1) {
            u32 a = tb[g] + 8 * k, c = g32(a);
            if (c <= n) { p32(a, g32(a + 4)); tou_uf(g * 8 + k); } else p32(a, c - n);
        }
    }
}

/* ---- synthetic engine: crank wheel 36-2-2-2 on TIN6 (capture 3FC, request 20), cams on TIN7 (3F8, 40) and
 * TIN9 (3F0, 80), one pulse per cam per two crank turns, vehicle speed pulses on TIN8 (TML1 FF4, 10).
 * The interrupt 18DD8 switches the active edge itself, so both edges of every pulse are reported. ---- */
double engine_rpm, engine_ramp_ms, engine_start_ms, speed_hz, cam_deg[2] = { 100, 100 };
bool crank_reverse;
static double eng_deg, spd_ph; static u64 eng_last;
static bool tooth(int k) {                 /* missing: 2 after 13 teeth, 2 after 16 more, 2 after 1 more */
    if (crank_reverse) k = 35 - k;
    return !(k == 13 || k == 14 || k == 31 || k == 32 || k == 34 || k == 35);
}
static void capture(u32 reg, u32 ct, u8 bit) { p32(reg, g32(ct)); sfr[0x235] |= bit; }
static void engine_poll(void) {
    u64 d = cpu.icount - eng_last; eng_last = cpu.icount;
    double ms = cpu.icount / (CPU_MHZ * 1e3) - engine_start_ms;
    if (speed_hz > 0) { int a = (int)(spd_ph * 2); spd_ph += speed_hz * d / (CPU_MHZ * 1e6); if ((int)(spd_ph * 2) != a) capture(0xFF4, 0xFE0, 0x10); }
    if (engine_rpm <= 0 || ms < 0) return;
    double rpm = ms < engine_ramp_ms ? 200 + (engine_rpm - 200) * ms / engine_ramp_ms : engine_rpm, was = eng_deg;
    eng_deg += rpm * 6 * d / (CPU_MHZ * 1e6);
    int h0 = (int)(was / 5), h1 = (int)(eng_deg / 5);          /* 5 degree steps: tooth edge up, edge down */
    if (h0 != h1 && tooth(h1 / 2 % 36)) capture(0x3FC, 0x3E0, 0x20);
    for (int c = 0; c < 2; c++) {                              /* cam c pulses in turn c of the cycle */
        double p = 360 * c + cam_deg[c];
        for (int k = 0; k < 2; k++) if (was < p + 10 * k && eng_deg >= p + 10 * k) { if (c) capture(0x3F0, 0x3E0, 0x80); else capture(0x3F8, 0x3E0, 0x40); }
    }
    if (eng_deg >= 720) eng_deg -= 720;
}

/* ---- ADC: conversion results are always ready ---- */
static void adc_load(int u) {
    u32 b = u ? 0xA80 : 0x80;
    for (int i = 0; i < 16; i++) { p16(b + 0x10 + 2 * i, adc[u][i] & 0x3FF); sfr[b + 0x51 + 2 * i] = adc[u][i] >> 2; }
}

/* ---- register access ---- */
static bool is_status(u32 o, u8 *keepmask) {   /* bits where writing 1 keeps, writing 0 clears */
    switch (o) {
    case 0x230: case 0x23A: case 0x23C: case 0x400: case 0x408: case 0x100: case 0xA00:
    case 0x7D3: case 0xBD3: case 0xCD3: case 0x7E3: case 0xBE3: case 0xCE3: *keepmask = 0xFF; return true;
    case 0x232: case 0x233: case 0x234: case 0x235: case 0x236: case 0x237: case 0x238: case 0x239:
    case 0x23E: case 0x23F: *keepmask = 0xF0; return true;
    case 0x100C: case 0x100D: *keepmask = 0xFF; return true;
    }
    return false;
}
u32 sfr_r(u32 o, int sz) {
    if (o == 0) {                                 /* IVECT: accept the interrupt */
        int n = best_irq();
        if (n < 0) return 0x94;
        sfr[4] = sfr[0x7E - n] & 7;
        irq_edge &= ~(1u << n);
        board.irqs[n]++;
        return 0x94 + 4 * n;
    }
    if ((o >= 0x90 && o < 0xF0) ) adc_load(0);
    if ((o >= 0xA90 && o < 0xAF0)) adc_load(1);
    if (o >= 0x240 && o < 0x400) timers();
    if (o >= 0x700 && o < 0x717) {               /* pin level: output latch or external input */
        u32 v = 0;
        for (int k = 0; k < sz; k++) { u32 p = o - 0x700 + k; u8 dir = sfr[0x720 + p];
            v = v << 8 | ((sfr[0x700 + p] & dir) | (port_in[p] & ~dir)); }
        return v;
    }
    u32 v = sz == 4 ? g32(o) : sz == 2 ? g16(o) : sfr[o];
    for (int c = 0; c < 6; c++) {
        u32 b = sio_base[c];
        if (o + sz > b + 4 && o <= b + 5) sfr[b + 6] &= (sfr[b + 6] & 0x08) ? 0xFF : ~0x27;    /* reading RXB clears RFIN and errors, except after overrun */
    }
    return v;
}
void sfr_w(u32 o, u32 v, int sz) {
    for (int k = 0; k < sz; k++) {
        u32 a = o + k; u8 b = v >> (8 * (sz - 1 - k)), keep, old = sfr[a];
        if (is_status(a, &keep)) { sfr[a] = (old & b & keep) | (b & ~keep); continue; }
        if (a == 0x2FE || a == 0x2FF) { u8 pro = sfr[a - 2]; sfr[a] = (old & pro) | (b & ~pro); continue; }
        if (a == 0x3BE || a == 0x3BF) { u8 pro = sfr[a - 2]; sfr[a] = (old & pro) | (b & ~pro); continue; }
        if (a == 0x7DF || a == 0xBDF || a == 0xCDF) { u8 pro = sfr[a - 2]; sfr[a] = (old & pro) | (b & ~pro); continue; }
        if (a == 0x707 && ((old ^ b) & WDT_BIT)) {
            u64 gap = cpu.icount - board.wdt_last;
            if (board.wdt_toggles && gap > board.wdt_max_gap) board.wdt_max_gap = gap;
            board.wdt_last = cpu.icount; board.wdt_toggles++;
        }
        int sc = -1; for (int c = 0; c < 6; c++) if ((a & ~7u) == sio_base[c]) sc = c;
        if (sc >= 0 && (a & 7) == 0) {                       /* TCNT: only CDIV and TEN are writable */
            sfr[a] = (old & 0x06) | (b & 0x31);
            if (!(b & 1)) sfr[a] = (sfr[a] & ~0x04) | 0x02, sio[sc].tx_busy = false;
            else if (!(old & 1)) sio_tx_empty(sc);
            continue;
        }
        if (sc >= 0 && (a & 7) == 6) { sfr[a] = (b & 0x10) ? (old & 0x6F) | 0x10 : 0; continue; }   /* RCNT: REN */
        if (sc >= 0 && (a & 6) == 4) continue;               /* RXB is read only */
        if (a >= 0x410 && a < 0x460 && !(a & 7) ) { sfr[a] = (b & ~0x40) | (old & b & 0x40); continue; }
        if (a == 0x1002 || a == 0x1003) continue;            /* CAN0STAT is read only */
        sfr[a] = b;
        if (a == 0x1001) p16(0x1002, (g16(0x1002) & ~0x0100) | ((b & 0x11) ? 0x0100 : 0));
        if (a >= 0x1050 && a < 0x1060) {
            sfr[a] = (b & 0xFC) | (old & b & 0x01);
            if ((b & 0xC1) == 0x80 && !can_tx_done[a - 0x1050]) { sfr[a] |= 0x02; can_tx_done[a - 0x1050] = cpu.icount + CAN_FRAME; }
            else if (!(b & 0x80)) can_tx_done[a - 0x1050] = 0;
        }
        if (a == 0x101) for (int c = 0; c < 2; c++)          /* mask opened while the buffer is empty */
            if ((b & ~old & (0x80 >> 2 * c)) && (sfr[sio_base[c]] & 3) == 3) sio_irq(c, true);
        if (a == 0x80 || a == 0xA80) if (b & 0x01) sfr[a] = (b & ~0x01) | 0x04;   /* start (01) -> complete (04) at once */
    }
    if (trace_ports && o >= 0x700 && o < 0x760) port_log();
    if (eeprom_on && o <= 0x72F && o + sz > 0x70F) ee_poll();
    if (o >= 0x460 && o < 0x47A) { int c = (o - 0x460) >> 1; if (c < 5) dma_event(c, 0); else if (c >= 8) dma_event(c - 3, 0); }
    for (int c = 0; c < 6; c++) if (o + sz == sio_base[c] + 4 && o >= sio_base[c] + 2) sio_write_txb(c, sfr[sio_base[c] + 3]);
}

void board_reset(void) {
    memset(sfr, 0, sizeof sfr);
    sfr[4] = 7;
    for (int i = 0x60; i < 0x80; i++) sfr[i] = 7;
    for (int c = 0; c < 6; c++) { sfr[sio_base[c]] = 0x12; sio[c].tx_busy = false; }
    sfr[0x80] = sfr[0xA80] = 0x04;
    sfr[0x1001] = 0x11; sfr[0x1002] = 0x01; memset(can_tx_done, 0, sizeof can_tx_done);
    irq_edge = 0; dma_req = 0; tbase = cpu.icount / (CPU_MHZ / 10); memset(frac, 0, sizeof frac);
    board.wdt_last = cpu.icount;
    cpu_reset();
}
void board_tick(void) {
    if (cpu.icount / (CPU_MHZ / 10) - tbase >= 10) { timers(); engine_poll(); sio_poll(); can_poll(); }   /* 1 us resolution */
    if ((cpu.psw & PSW_IE) && best_irq() >= 0) cpu_ei();
    if (board.wdt_timeout && cpu.icount - board.wdt_last > board.wdt_timeout) {
        halted = true; halt_why = "external watchdog: P70 was not toggled in time";
    }
}
