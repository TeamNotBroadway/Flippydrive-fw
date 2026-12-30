#include <string.h>
#include "pico/multicore.h"
#include "hardware/flash.h"
#include "hardware/sync.h"
#include "audio.h"
#include "di_internal.h"
#include "diskio.h"
#include "ioexp.h"
#include "log.h"
#include "requests.h"

// Internal FatFs volume starts 3 MiB into flash.
#define FAT_SECTOR_SIZE 0x1000
#define FAT_SECTOR_COUNT 0xd00
#define FAT_FLASH_OFFSET 0x300000

static FATFS fs;
FIL di_file;
int di_fs, active_fs;
uint8_t fid_bitmap[32];

uint32_t di_error_status;
uint sm_di;
semaphore_t fd_sem;
mutex_t bus_mutex;
volatile bool bus_released;
uint8_t di_state;

// Transfer state kept with the other bus globals for the release object layout.
uint32_t qspi_dma_ch;
volatile uint32_t read_remaining;
bool esp_booted;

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
    DRESULT res = RES_PARERR;
    if (pdrv == 0) {
        memcpy(buff, (const void *)(XIP_NOCACHE_NOALLOC_BASE + FAT_FLASH_OFFSET + sector * FAT_SECTOR_SIZE),
               count * FAT_SECTOR_SIZE);
        res = RES_OK;
    }
    return res;
}

DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void *buff)
{
    DRESULT res = RES_PARERR;
    if (pdrv == 0) {
        switch (cmd) {
        case CTRL_SYNC: res = RES_OK; break;
        case GET_SECTOR_COUNT: if (buff) { *(LBA_t *)buff = FAT_SECTOR_COUNT; res = RES_OK; } break;
        case GET_SECTOR_SIZE: if (buff) { *(WORD *)buff = FAT_SECTOR_SIZE; res = RES_OK; } break;
        case GET_BLOCK_SIZE: if (buff) { *(DWORD *)buff = 1; res = RES_OK; } break;
        }
    }
    return res;
}

int mount_fat(void)
{
    puts("\nMounting internal FAT");
    FRESULT res = f_mount(&fs, "", 1);
    if (res != FR_OK) {
        printf("FAT filesystem failed to initialize, formatting (%d)\n", res);
        res = f_mkfs("", 0, 0, 0x4000);
        if (res != FR_OK) {
            printf("Unable to create FAT filesystem, aborting (%d)\n", res);
            for (;;)
                ;
        }
        res = f_mount(&fs, "", 1);
        if (res != FR_OK) {
            printf("FAT filesystem failed to initialize, aborting (%d)\n", res);
            for (;;)
                ;
        }
    }
    puts("Internal FAT Mounted");
    return 0;
}

DRESULT __not_in_flash_func(disk_write)(BYTE pdrv, const BYTE *buf, LBA_t sector, UINT count)
{
    DRESULT res = RES_PARERR;
    if (pdrv == 0) {
        mutex_enter_blocking(&qspi_flash_mutex);
        multicore_lockout_start_blocking();
        uint32_t ints = save_and_disable_interrupts();
        uint32_t off = (sector + 0x300) << 12;
        flash_range_erase(off, count << 12);
        flash_range_program(off, buf, count << 12);
        restore_interrupts(ints);
        multicore_lockout_end_blocking();
        mutex_exit(&qspi_flash_mutex);
        res = RES_OK;
    }
    return res;
}

int __not_in_flash_func(cmd_request_error)(uint32_t a, uint32_t b, uint32_t c)
{
    LOG("DI", "ERROR_STATUS\n");
    uint32_t err = di_error_status;
    pio_sm_put_blocking(pio0, sm_di,
                        di_state | (err << 24) | (err >> 24) | ((err << 8) & 0xff0000) | ((err >> 8) & 0xff00));
    if (err != 0) {
        io_expander_put(2, true);
        di_error_status = 0;
    }
    return 0;
}

int __not_in_flash_func(cmd_motor_stop)(uint32_t a, uint32_t b, uint32_t c)
{
    pio_sm_put_blocking(pio0, sm_di, 0);
    LOG("DI", "MOTOR_STOP\n");
    di_state = 4;
    if (di_error_status != 0) {
        io_expander_put(2, true);
        di_error_status = 0;
    }
    if (fileapi_is_fd_present(di_fs)) {
        int cur = active_fs;
        sleep_ms(5);
        io_expander_put(6, true);
        active_fs = di_fs;
        di_fs = cur;
        sleep_ms(1000);
        io_expander_put(6, false);
        di_state = 2;
    }
    return 0;
}

int __not_in_flash_func(cmd_inquire)(uint32_t a, uint32_t b, uint32_t c)
{
    pio_sm_put_blocking(pio0, sm_di, 1);
    pio_sm_put_blocking(pio0, sm_di, 0x26042220);
    pio_sm_put_blocking(pio0, sm_di, 6);
    pio_sm_put_blocking(pio0, sm_di, 0x0c000401);
    for (int i = 0; i < 4; i++)
        pio_sm_put_blocking(pio0, sm_di, 0);
    LOG("DI", "INQUIRE\n");
    if (di_error_status != 0) {
        io_expander_put(2, true);
        di_error_status = 0;
    }
    return 0;
}
