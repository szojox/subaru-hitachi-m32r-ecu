/* M32R/ECU (M32180/32182-class) CPU core - shared declarations */
#ifndef M32R_H
#define M32R_H
#include <stdint.h>
#include <stdio.h>
#include <stdbool.h>

typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64;
typedef int8_t s8; typedef int16_t s16; typedef int32_t s32; typedef int64_t s64;

#define FLASH_SIZE 0x80000u
#define SFR_BASE   0x800000u
#define SFR_SIZE   0x4000u
#define RAM_BASE   0x804000u
#define RAM_MAX    0x1C000u

/* PSW bits */
#define PSW_C   0x0001u
#define PSW_IE  0x0040u
#define PSW_SM  0x0080u
#define PSW_BC  0x0100u
#define PSW_BIE 0x4000u
#define PSW_BSM 0x8000u

/* anomalies = things correct firmware never does */
enum { AN_RIE, AN_AE, AN_PARALLEL, AN_UNMAPPED_R, AN_UNMAPPED_W, AN_FLASH_W,
       AN_EXEC, AN_SELFJUMP, AN_TRAP, AN_COUNT };
extern const char *an_name[AN_COUNT];

typedef struct {
    u32 r[16];            /* r[15] is the active SP */
    u32 spi, spu, psw, bpc, fpsr;
    u64 acc;
    u32 pc;
    u64 icount;           /* executed instructions */
    u64 an[AN_COUNT];
} Cpu;

extern Cpu cpu;
extern u8 flash[FLASH_SIZE], ram[RAM_MAX], sfr[SFR_SIZE];
extern u32 ram_size;
extern bool halted;       /* set by any part to stop the run loop */
extern const char *halt_why;
extern bool strict_parallel;
extern int  an_limit;     /* how many anomalies to print */

u32  mem_r(u32 a, int sz);
void mem_w(u32 a, u32 v, int sz);
u32  sfr_r(u32 off, int sz);
void sfr_w(u32 off, u32 v, int sz);
void anomaly(int kind, u32 addr, const char *fmt, ...);

void cpu_reset(void);
void cpu_step(void);      /* one word slot: a 32-bit insn or a 16-bit pair half */
bool cpu_ei(void);        /* external interrupt entry; false if masked */
void cpu_exception(u32 vector, u32 bpc);
int  disasm(u32 pc, char *out, size_t n); /* returns length 2/4 */
bool insn_valid(u32 pc, int *len);

#endif
