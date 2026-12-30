// Transfer control to an image in flash and provide CDC and FatFs I/O.
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "hardware/flash.h"
#include "hardware/structs/systick.h"
#include "hardware/structs/scb.h"
#include "hardware/structs/nvic.h"
#include "hardware/structs/resets.h"
#include "tusb.h"
#include "ff.h"
#include "diskio.h"
#include "bootloader.h"

__attribute__((noinline, noreturn)) void launch_app(uint32_t offset)
{
    uint32_t base = XIP_BASE + offset;
    systick_hw->csr &= ~1u;
    nvic_hw->icer = 0xffffffff;
    nvic_hw->icpr = 0xffffffff;
    hw_set_bits(&resets_hw->reset, 0xfffbedbf);
    register uint32_t sp asm("r1") = *(volatile uint32_t *)base;
    register uint32_t pc asm("r3") = *(volatile uint32_t *)(XIP_BASE + 4 + offset);
    scb_hw->vtor = base;
    __asm volatile("msr msp, %0 \n bx %1" : : "r"(sp), "r"(pc));
    for (;;)
        __wfi();
}

void cdc_printf(const char *fmt, ...)
{
    static char str[0x80];
    va_list ap;
    va_start(ap, fmt);
    int n = vsprintf(str, fmt, ap);
    va_end(ap);
    tud_cdc_n_write(0, str, n);
    tud_cdc_n_write_flush(0);
}

DSTATUS disk_status(BYTE pdrv)
{
    return pdrv != 0;
}

DSTATUS disk_initialize(BYTE pdrv)
{
    return pdrv != 0;
}

DRESULT disk_read(BYTE pdrv, BYTE *buff, LBA_t sector, UINT count)
{
    DRESULT r = 4;
    if (pdrv == 0) {
        memcpy(buff, (const void *)((sector + 0x13300) * 0x1000), count << 12);
        r = 0;
    }
    return r;
}

DRESULT disk_write(BYTE pdrv, const BYTE *buff, LBA_t sector, UINT count)
{
    DRESULT r = 4;
    if (pdrv == 0) {
        multicore_lockout_start_blocking();
        uint32_t irq = save_and_disable_interrupts();
        uint32_t off = (sector + 0x300) * 0x1000;
        flash_range_erase(off, count << 12);
        flash_range_program(off, buff, count << 12);
        restore_interrupts(irq);
        multicore_lockout_end_blocking();
        r = 0;
    }
    return r;
}

DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void *buff)
{
    DRESULT res = RES_PARERR;
    if (pdrv == 0) {
        switch (cmd) {
        case CTRL_SYNC: res = RES_OK; break;
        case GET_SECTOR_COUNT: if (buff) { *(LBA_t *)buff = 0xd00; res = RES_OK; } break;
        case GET_SECTOR_SIZE: if (buff) { *(WORD *)buff = 0x1000; res = RES_OK; } break;
        case GET_BLOCK_SIZE: if (buff) { *(DWORD *)buff = 1; res = RES_OK; } break;
        }
    }
    return res;
}
