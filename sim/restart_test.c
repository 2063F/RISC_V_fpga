// restart_test.c - Back to _start by a trap while hart 1 runs (tb_restart.v)
//
// The first pass starts hart 1 and raises an ECALL with mtvec = 0, which runs
// _start again. The second pass checks that crt0.S has set up .rodata, .data
// and .bss again, and reports in the LED register: 1 = good, 2 = bad.
//
//   riscv64-unknown-elf-gcc -march=rv32imac_zicsr -mabi=ilp32 -O2 -nostdlib
//     -nostartfiles -I examples -T tools/link_mp.ld tools/crt0.S
//     sim/restart_test.c -o restart_test.elf
//   riscv64-unknown-elf-objcopy -O binary restart_test.elf restart_test.bin
//   python3 tools/bin2hex.py restart_test.bin > sim/restart_test.hex
#include "mp.h"

#define LED_CTRL (*(volatile unsigned int *)0x80000020)

// volatile: read from memory, not folded into the code
static const volatile unsigned int in_rodata = 0x12345678u;
static volatile unsigned int in_data = 0x9ABCDEF0u;
static volatile unsigned int in_bss;

// Survives the restart; the simulated RAM starts out as zeros
static volatile unsigned int passes __attribute__((section(".noinit")));

int main(void)
{
    if (passes++ == 0) {
        in_data = 1;
        in_bss = 1;
        hart_start(1);
        __asm__ volatile ("ecall");
    }
    LED_CTRL = (in_rodata == 0x12345678u && in_data == 0x9ABCDEF0u && in_bss == 0) ? 1 : 2;
    for (;;)
        ;
}
