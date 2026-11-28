#include <stdio.h>
#include <stdlib.h>
#include "pico/stdlib.h"
#include "pico/stdio_usb.h"
#include "pico/multicore.h"
#include "pico/util/queue.h"
#include "pico/mutex.h"
#include "hardware/i2c.h"
#include "hardware/structs/padsbank0.h"
#include "ioexp.h"
#include "main_ode.h"
#include "log.h"
#include "pico/sem.h"
#include "hardware/pio.h"
#include "hardware/dma.h"
#include "hardware/irq.h"
#include <string.h>
#include "ff.h"
#include "diskio.h"
#include <strings.h>
#include "pico/runtime.h"
#include "flippy.h"
#include <stdint.h>
#include <stdbool.h>
#include "pico/flash.h"
#include "hardware/flash.h"
#include "hardware/sync.h"
#include "hardware/structs/busctrl.h"
#include "hardware/structs/watchdog.h"
#include "hardware/gpio.h"
#include "hardware/structs/sio.h"
#include "hardware/watchdog.h"
#include "pico/critical_section.h"
// The drive-interface side of core 0. Names are ours.

#define DI_PIN_DSTRB 28
#define DI_PIN_DIR 27

uint32_t di_error_status;
uint di_sm;
extern uint di_offset;
semaphore_t di_sem;

static inline void di_sm_stop(void)
{
    pio_sm_set_enabled(pio0, di_sm, false);
    gpio_put(DI_PIN_DSTRB, 1);
    gpio_set_dir(DI_PIN_DSTRB, GPIO_OUT);
    gpio_set_function(DI_PIN_DSTRB, GPIO_FUNC_SIO);
    pio_sm_drain_tx_fifo(pio0, di_sm);
    pio_sm_clear_fifos(pio0, di_sm);
    pio_sm_restart(pio0, di_sm);
}

static inline void di_sm_start(void)
{
    pio_sm_exec_wait_blocking(pio0, di_sm, pio_encode_set(pio_x, 8) | pio_encode_sideset(1, 1));
    pio_sm_exec_wait_blocking(pio0, di_sm, pio_encode_set(pio_y, 2) | pio_encode_sideset(1, 1));
    pio_sm_exec_wait_blocking(pio0, di_sm, pio_encode_jmp(di_offset) | pio_encode_sideset(1, 1));
    gpio_set_function(DI_PIN_DSTRB, GPIO_FUNC_PIO0);
    pio_sm_set_enabled(pio0, di_sm, true);
}

extern uint8_t di_buffer[0x4000];
extern int di_dma_chan;

mutex_t bus_mutex;
volatile bool bus_released;
// FatFs disk glue: a FAT volume in flash, 0xd00 sectors of 4 KiB from 3 MiB in.
// mount_fat is our name.

#define FAT_SECTOR_SIZE 0x1000
#define FAT_SECTOR_COUNT 0xd00
#define FAT_FLASH_OFFSET 0x300000

static FATFS fs;
// inih handler for /config.ini. Names are ours.

extern int ini_result;
extern struct ipc_cfg_t ipc_cfg;
// RAM-resident DI worker (core 1), DI command handlers and flash write, first part. Names are ours.

extern uint di_sm;
extern uint di_offset;
extern uint32_t di_error_status;
extern semaphore_t di_sem;
extern mutex_t flash_mutex;
extern const struct pio_program ai_program;
extern uint ai_sm;
extern uint ai_offset;
extern DIR root_dir;
extern FIL di_file;
extern int di_dma_chan;
uint8_t di_state;
extern uint8_t root_dir_res;
extern uint8_t root_dir_open;
extern int mount_h2;
extern int mount_h1;
extern bool disc_valid(int v);
extern int di_dispatch(uint32_t a, uint32_t b, uint32_t c);
extern void di_setup(void);
void di_dma_irq(void);
void dma_irq0(void);
void di_gpio_irq(uint gpio, uint32_t events);
// RAM-resident DI GPIO IRQ handler and bypass-mode entry. Names are ours.
#define DI_PIN_BRK 21
#define DI_PIN_RESET 26
extern uint di_dir_sm_lo;
extern uint di_dir_sm_hi;
extern uint8_t di_state;
extern void bus_acquire(void);
extern void audio_reset(void);
extern void audio_dma_deinit(void);
extern void bypass_wait(void);

// Raw instructions: the original's bypass program, not decoded.
static const uint16_t bypass_instr[8] = {0xe02b, 0x209a, 0x201b, 0x2019, 0x2099, 0x4008, 0x0043, 0x209b};
extern const struct pio_program bypass_program;

static inline pio_sm_config bypass_program_get_default_config(uint offset)
{
    pio_sm_config c = pio_get_default_sm_config();
    sm_config_set_wrap(&c, offset, offset + 7);
    return c;
}
// RAM-resident DI commands: SEEK (0xAB), READ (0xA8) and WKF (0xDF). Names are ours.
extern uint8_t root_dir_res;
extern uint8_t net_stream_active;
extern bool disc_is_file(int v);
extern bool id_bitmap_test(uint8_t idx);
extern void di_stream_file(uint32_t len);
extern int di_stream_net(uint32_t addr, uint32_t len, uint sm, uint32_t fd);
// RAM-resident IPC command dispatcher (ESP link / SD file commands, jump table on a & 31). Names are ours.

#define DI_READ_ERROR DI_ERR_READ
#define DI_BAD_FD DI_ERR_BAD_HANDLE
extern uint8_t di_buffer[0x4000];
extern uint8_t root_dir_open;
extern void id_bitmap_set(uint32_t idx, int val);
extern int ini_parse_string(const char *str, int (*handler)(void *, const char *, const char *, const char *),
                            void *user);
extern int config_ini_handler(void *user, const char *section, const char *name, const char *value);

extern int req_status(uint8_t *buf, uint8_t arg);
extern int req_net_disable(void);
extern int req_net_status(uint8_t *buf);
extern int req_fs_info(uint8_t *buf);
extern int req_close(uint8_t arg);
extern int req_readdir(uint8_t *buf, uint8_t arg);
extern int req_open(struct fd_path_req *p);
extern int req_rename(struct fd_rename_req *p);
extern int req_write(uint8_t *p, uint8_t arg);
extern int req_config_set(struct ipc_cfg_t *p);
extern int req_presence(uint8_t *p);
extern int req_remote(uint8_t *p);
extern int req_unlink(struct fd_path_req *p);
extern int req_mkdir(struct fd_path_req *p);
extern void req_clear_busy(void);
extern uint8_t ipc_cfg_dirty;
extern uint8_t ipc_open_ro;
extern uint64_t di_file_size;

#define PUT(v)                                  \
    do {                                        \
        pio_sm_put_blocking(pio0, di_sm, (v));  \
        (void)gpio_get_all();                   \
    } while (0)

static inline void send_words(const uint32_t *p, const uint32_t *end)
{
    do {
        PUT(*p);
        p++;
    } while (p != end);
}
// Placeholders for functions main calls that are not decompiled yet, so the image links.
// They are not the original's behaviour (docs/HACKS.md).

// Raw instructions from the original's struct at 0x10093d10; not decoded to .pio source.
static const uint16_t ai_instr[10] = {0x2a96, 0x2a16, 0x2096, 0x8080, 0xe05f, 0x2a96, 0x2018, 0x6001, 0x2a98, 0x0086};
extern const struct pio_program ai_program;
extern uint ai_offset;
extern DIR root_dir;
FIL di_file;
int mount_h2, mount_h1;
uint32_t esp_dma_ch;
volatile uint32_t esp_remaining;
bool esp_booted;
extern uint8_t net_stream_active;
extern uint8_t ipc_cfg_dirty;
extern uint8_t ipc_open_ro;
extern int ini_result;
extern uint64_t di_file_size;
extern struct ipc_cfg_t ipc_cfg;
uint8_t id_bitmap[32];
// RAM-resident audio DMA IRQ handler, AUDIO_SRC_CONFIG command, bitmap helpers and DI PIO setup. Names are ours.

#define AUD_BUFS 9
#define AUD_CHUNK 0x1240
#define AUD_BUF_WORDS 0xff8
#define aud_pcm (*(uint32_t (*)[AUD_BUFS][AUD_BUF_WORDS])esp_rx.data)

extern volatile uint8_t aud_buf_state[AUD_BUFS];
extern volatile int aud_next_buf;
extern uint32_t aud_pos, aud_end, aud_cur_start, aud_cur_len, aud_loop_start, aud_last_len, aud_next_start, aud_next_len;
extern mutex_t aud_mutex;
extern uint di_sm, di_offset;
void audio_dma_start(int buf);
void audio_dma_init(void);
void di_ack_error(void);
extern volatile int aud_playing, aud_loop;
extern volatile int aud_enabled;
extern int aud_dma_a, aud_dma_b;
void audio_stop(void);

// Per-index bit table; the flag byte disables lookups (bit 0 of the table is treated as set).
extern uint8_t id_bitmap[];

// Three-instruction program on two state machines that drive the data pins' direction
// (sideset pindirs on GPIO 0-3 and 4-7).
static const uint16_t di_dir_instructions[] = {0x3e9a, 0x209b, 0x3e1b};
static const struct pio_program di_dir_program = {di_dir_instructions, 3, -1};

// The DI bus state machine; words and bytes of the commands go through it.
static const uint16_t di_instructions[] = {
    0x309a, 0x301b, 0x2019, 0x2099, 0x4008, 0x0042, 0x3019, 0x3099, 0x5008, 0x1086, 0x309b,
    0x3019, 0x6308, 0xf321, 0x6308, 0xb142, 0x10d2, 0x100c, 0xb042, 0x6308, 0x1353, 0x100b,
};
static const struct pio_program di_program = {di_instructions, 22, -1};

extern uint di_dir_sm_lo, di_dir_sm_hi;

static inline pio_sm_config di_dir_program_get_default_config(uint offset);
static inline pio_sm_config di_program_get_default_config(uint offset);
void bus_acquire(void);
void set_cmd_handler(int cmd, int (*handler)(void));
DSTATUS disk_status(BYTE pdrv);
DSTATUS disk_initialize(BYTE pdrv);
DRESULT disk_read(BYTE pdrv, BYTE *buff, LBA_t sector, UINT count);
DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void *buff);
int mount_fat(void);
int config_ini_handler(void *user, const char *section, const char *name, const char *value);
void di_setup(void);
DRESULT __not_in_flash_func(disk_write)(BYTE pdrv, const BYTE *buf, LBA_t sector, UINT count);
int __not_in_flash_func(cmd_request_error)(void);
int __not_in_flash_func(cmd_motor_stop)(void);
int __not_in_flash_func(cmd_inquire)(void);
void __not_in_flash_func(di_dma_irq)(void);
void __not_in_flash_func(di_worker)(void);
void __not_in_flash_func(di_ack_error)(void);
int __not_in_flash_func(cmd_seek)(uint32_t a, uint32_t offset);
int __not_in_flash_func(cmd_read)(uint32_t a, uint32_t offset, uint32_t len);
int __not_in_flash_func(cmd_wkf)(void);
int __not_in_flash_func(cmd_ipc)(uint32_t a, uint32_t b, uint32_t c);

static inline pio_sm_config di_dir_program_get_default_config(uint offset);
static inline pio_sm_config di_program_get_default_config(uint offset);
DSTATUS disk_status(BYTE pdrv);
DSTATUS disk_initialize(BYTE pdrv);
DRESULT disk_read(BYTE pdrv, BYTE *buff, LBA_t sector, UINT count);
DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void *buff);
int mount_fat(void);
int config_ini_handler(void *user, const char *section, const char *name, const char *value);
void di_setup(void);
DRESULT __not_in_flash_func(disk_write)(BYTE pdrv, const BYTE *buf, LBA_t sector, UINT count);
int __not_in_flash_func(cmd_request_error)(void);
int __not_in_flash_func(cmd_motor_stop)(void);
int __not_in_flash_func(cmd_inquire)(void);
void __not_in_flash_func(di_dma_irq)(void);
void __not_in_flash_func(di_worker)(void);
void __not_in_flash_func(di_ack_error)(void);
int __not_in_flash_func(cmd_seek)(uint32_t a, uint32_t offset);
int __not_in_flash_func(cmd_read)(uint32_t a, uint32_t offset, uint32_t len);
int __not_in_flash_func(cmd_wkf)(void);
int __not_in_flash_func(cmd_ipc)(uint32_t a, uint32_t b, uint32_t c);

static inline pio_sm_config di_dir_program_get_default_config(uint offset)
{
    pio_sm_config c = pio_get_default_sm_config();
    sm_config_set_wrap(&c, offset + 1, offset + 2);
    sm_config_set_sideset(&c, 4, false, true);
    return c;
}

static inline pio_sm_config di_program_get_default_config(uint offset)
{
    pio_sm_config c = pio_get_default_sm_config();
    sm_config_set_wrap(&c, offset, offset + 21);
    sm_config_set_sideset(&c, 1, false, false);
    return c;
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
    mutex_enter_blocking(&flash_mutex);
    multicore_lockout_start_blocking();
    uint32_t ints = save_and_disable_interrupts();
    uint32_t off = (sector + 0x300) << 12;
    flash_range_erase(off, count << 12);
    flash_range_program(off, buf, count << 12);
    restore_interrupts(ints);
    multicore_lockout_end_blocking();
    mutex_exit(&flash_mutex);
    res = RES_OK;
    }
    return res;
}

int __not_in_flash_func(cmd_request_error)(void)
{
    LOG("DI", "ERROR_STATUS\n");
    uint32_t err = di_error_status;
    pio_sm_put_blocking(pio0, di_sm,
                        di_state | (err << 24) | (err >> 24) | ((err << 8) & 0xff0000) | ((err >> 8) & 0xff00));
    if (err != 0) {
        ioexp_set_pin(2, true);
        di_error_status = 0;
    }
    return 0;
}

int __not_in_flash_func(cmd_motor_stop)(void)
{
    pio_sm_put_blocking(pio0, di_sm, 0);
    LOG("DI", "MOTOR_STOP\n");
    di_state = 4;
    if (di_error_status != 0) {
        ioexp_set_pin(2, true);
        di_error_status = 0;
    }
    if (disc_valid(mount_h2)) {
        int cur = mount_h1;
        sleep_ms(5);
        ioexp_set_pin(6, true);
        mount_h1 = mount_h2;
        mount_h2 = cur;
        sleep_ms(1000);
        ioexp_set_pin(6, false);
        di_state = 2;
    }
    return 0;
}

int __not_in_flash_func(cmd_inquire)(void)
{
    pio_sm_put_blocking(pio0, di_sm, 1);
    pio_sm_put_blocking(pio0, di_sm, 0x26042220);
    pio_sm_put_blocking(pio0, di_sm, 6);
    pio_sm_put_blocking(pio0, di_sm, 0x0c000401);
    for (int i = 0; i < 4; i++)
        pio_sm_put_blocking(pio0, di_sm, 0);
    LOG("DI", "INQUIRE\n");
    if (di_error_status != 0) {
        ioexp_set_pin(2, true);
        di_error_status = 0;
    }
    return 0;
}

// DMA the next len bytes of di_file to the DI state machine, 512 at a time; zeros past EOF.
void __not_in_flash_func(di_stream_file)(uint32_t len)
{
    int ch = dma_claim_unused_channel(true);
    dma_channel_config c = dma_channel_get_default_config(ch);
    channel_config_set_dreq(&c, pio_get_dreq(pio0, di_sm, true));
    dma_channel_configure(ch, &c, &pio0->txf[di_sm], NULL, 0, false);
    if (len != 0) {
        uint8_t buf[512];
        do {
            uint32_t n = len > 512 ? 512 : len;
            UINT got;
            if (f_read(&di_file, buf, n, &got) != FR_OK) {
                LOG("DI", "FLASH READ ERROR\n");
                return;
            }
            if (got == 0) {
                got = n;
                memset(buf, 0, (int)n);
            }
            uint32_t words = (got + 3) >> 2;
            dma_channel_set_read_addr(ch, buf, false);
            len -= got;
            dma_channel_set_trans_count(ch, words, true);
            dma_channel_wait_for_finish_blocking(ch);
        } while (len != 0);
    }
    dma_channel_cleanup(ch);
    dma_channel_unclaim(ch);
}

// DIR falling: restart the state machine. BRK rising: reset the bus. RESET level: drive reset.
void __not_in_flash_func(di_gpio_irq)(uint gpio, uint32_t events)
{
    if (gpio == DI_PIN_DIR && (events & GPIO_IRQ_EDGE_FALL)) {
        di_sm_stop();
        sem_init(&di_sem, 0, 1);
        di_sm_start();
        gpio_set_irq_enabled(DI_PIN_DIR, GPIO_IRQ_EDGE_FALL, false);
    }
    if (gpio == DI_PIN_BRK && (events & GPIO_IRQ_EDGE_RISE)) {
        di_sm_stop();
        sem_init(&di_sem, 0, 1);
        gpio_put(DI_PIN_BRK, 0);
        gpio_set_dir(DI_PIN_BRK, GPIO_OUT);
        LOG("DI", "BRK received\n");
        busy_wait_ms(50);
        gpio_set_dir(DI_PIN_BRK, GPIO_IN);
        di_sm_start();
    }
    if (gpio == DI_PIN_RESET) {
        if (events & GPIO_IRQ_LEVEL_LOW) {
            gpio_set_irq_enabled(DI_PIN_RESET, GPIO_IRQ_LEVEL_LOW, false);
            di_sm_stop();
            sem_init(&di_sem, 0, 1);
            di_state = 5;
            audio_reset();
            di_sm_start();
            LOG("DI", "Reset drive\n");
            gpio_set_irq_enabled(DI_PIN_RESET, GPIO_IRQ_LEVEL_HIGH, true);
        } else if (events & GPIO_IRQ_LEVEL_HIGH) {
            gpio_set_irq_enabled(DI_PIN_RESET, GPIO_IRQ_LEVEL_HIGH, false);
            gpio_set_irq_enabled(DI_PIN_RESET, GPIO_IRQ_LEVEL_LOW, true);
        }
    }
    gpio_acknowledge_irq(gpio, events);
}
