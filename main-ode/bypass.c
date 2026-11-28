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

extern uint32_t di_error_status;
extern uint di_sm;
uint di_offset;
extern semaphore_t di_sem;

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
int di_dma_chan = -1;

extern mutex_t bus_mutex;
extern volatile bool bus_released;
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
extern uint8_t di_state;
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
const struct pio_program bypass_program = {.instructions = bypass_instr, .length = 8, .origin = -1};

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
extern FIL di_file;
extern int mount_h2, mount_h1;
extern uint32_t esp_dma_ch;
extern volatile uint32_t esp_remaining;
extern bool esp_booted;
extern uint8_t net_stream_active;
extern uint8_t ipc_cfg_dirty;
extern uint8_t ipc_open_ro;
extern int ini_result;
extern uint64_t di_file_size;
extern struct ipc_cfg_t ipc_cfg;
extern uint8_t id_bitmap[32];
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

uint di_dir_sm_lo, di_dir_sm_hi;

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

void __not_in_flash_func(di_dma_irq)(void)
{
    dma_channel_cleanup(di_dma_chan);
    dma_channel_unclaim(di_dma_chan);
    di_dma_chan = -1;
    sem_release(&di_sem);
}

// Bypass mode: wait for the exit command (0xDC, magic words), restarting the DI state
// machine whenever GPIO 26 is low.
void __not_in_flash_func(bypass_wait)(void)
{
    for (;;) {
        uint sm = di_sm;
        if (pio_sm_get_rx_fifo_level(pio0, sm) > 2) {
            uint32_t a = pio0->rxf[sm];
            uint32_t b = pio0->rxf[sm];
            uint32_t c = pio0->rxf[sm];
            if ((a >> 24) == DI_CMD_BYPASS && b == BYPASS_EXIT_B && c == BYPASS_EXIT_C) {
                LOG("DI", "Exiting Bypass\n");
                return;
            }
            LOG("DI", "CMD,%08X,%08X,%08X\n", a, b, c);
            sm = di_sm;
        }
        if (!gpio_get(26)) {
            pio_sm_set_enabled(pio0, sm, false);
            pio_sm_clear_fifos(pio0, sm);
            pio_sm_restart(pio0, sm);
            pio_sm_exec_wait_blocking(pio0, sm, pio_encode_jmp(di_offset));
            pio_sm_set_enabled(pio0, sm, true);
        }
    }
}

// Tear down the DI state machines and run the bypass program until bypass_wait sees the exit
// command, then bring DI back up.
int __not_in_flash_func(bypass_enter)(void)
{
    pio_sm_put_blocking(pio0, di_sm, 0);
    LOG("DI", "Entering Bypass\n");
    bus_release();
    pio_sm_set_enabled(pio0, di_sm, false);
    pio_sm_drain_tx_fifo(pio0, di_sm);
    pio_sm_clear_fifos(pio0, di_sm);
    pio_sm_restart(pio0, di_sm);
    sem_init(&di_sem, 0, 1);
    gpio_set_irq_enabled(DI_PIN_BRK, GPIO_IRQ_EDGE_RISE, false);
    gpio_set_irq_enabled(DI_PIN_RESET, GPIO_IRQ_LEVEL_LOW | GPIO_IRQ_LEVEL_HIGH, false);
    gpio_set_irq_enabled(DI_PIN_DIR, GPIO_IRQ_EDGE_FALL, false);
    irq_set_enabled(IO_IRQ_BANK0, false);
    pio_sm_set_enabled(pio0, di_dir_sm_lo, false);
    pio_sm_set_enabled(pio0, di_dir_sm_hi, false);
    audio_reset();
    audio_dma_deinit();
    pio_clear_instruction_memory(pio0);
    pio_sm_unclaim(pio0, di_sm);
    pio_sm_unclaim(pio0, di_dir_sm_lo);
    pio_sm_unclaim(pio0, di_dir_sm_hi);
    di_offset = pio_add_program(pio0, &bypass_program);
    uint sm = pio_claim_unused_sm(pio0, true);
    uint off = di_offset;
    di_sm = sm;
    pio_sm_config c = bypass_program_get_default_config(off);
    sm_config_set_in_shift(&c, false, true, 32);
    sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_RX);
    pio_sm_init(pio0, sm, off, &c);
    pio_sm_set_enabled(pio0, sm, true);
    bypass_wait();
    pio_sm_set_enabled(pio0, di_sm, false);
    pio_clear_instruction_memory(pio0);
    pio_sm_unclaim(pio0, di_sm);
    bus_acquire();
    di_setup();
    ioexp_set_pin(6, false);
    return 0;
}
