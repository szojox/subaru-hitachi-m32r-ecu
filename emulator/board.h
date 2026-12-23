/* Subaru/Hitachi 22611-AM130 board model around the M32R/ECU core */
#ifndef BOARD_H
#define BOARD_H
#include "m32r.h"

#define CPU_MHZ 40              /* maximum of the M32170; 1 instruction = 1 cycle, timing is approximate */
#define WDT_BIT 0x80            /* P7DATA bit toggled by the firmware (loader 0xCE0, app 0x56D8) */

typedef struct {
    u64 wdt_last, wdt_toggles, wdt_max_gap;
    u64 wdt_timeout;            /* instructions; 0 = do not reset */
    u64 irqs[32];               /* accepted per vector index */
    u64 resets, soft_restarts;
    u64 sio_tx[6], can_tx, can_rx;
} Board;
extern Board board;
extern u16 adc[2][16];
extern double engine_rpm, engine_ramp_ms, engine_start_ms, speed_hz, cam_deg[2];
extern bool crank_reverse;
extern u16 eeprom[256]; extern bool eeprom_on; extern u32 eeprom_writes;
extern bool trace_sio, trace_ports, trace_can;
extern u8 port_in[32];          /* P2 bit 0x10 = ignition switch */

void board_reset(void);         /* power-on or watchdog reset of all peripherals */
void board_tick(void);          /* call every TICK_INSNS instructions */
void sio_host_send(int ch, const u8 *d, int n);  /* queue bytes to the ECU */
int  sio_host_recv(int ch, u8 *d, int max);      /* bytes the ECU sent */
void can_host_send(int id, const u8 *d, int n);   /* one CAN frame to the ECU */
#define TICK_INSNS 32
#endif
