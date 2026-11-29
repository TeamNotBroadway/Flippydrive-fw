#include <stdint.h>
#include <stdbool.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "pico/stdio_usb.h"
#include "hardware/i2c.h"
#include "hardware/uart.h"
#include "hardware/gpio.h"
#include "hardware/watchdog.h"
#include "hardware/structs/padsbank0.h"
#include "hardware/structs/sio.h"
#include "hardware/structs/systick.h"
#include "hardware/structs/scb.h"
#include "hardware/structs/nvic.h"
#include "hardware/structs/resets.h"
#include "tusb.h"
#include "ff.h"
#include "diskio.h"

#include "../main-ode/flippy.h"

#include "bootloader.h"
#include "hardware/flash.h"
#include "pico/mutex.h"
#include "hardware/pio.h"
#include "hardware/structs/busctrl.h"
// Bootloader app code: ESP32 reset/boot wait, SD update copy, update sequencing, main loop. Names are ours.
#define REQ_MAGIC ESP_REQ_MAGIC

void expander_set(uint pin, bool on);
void expander_init(void);
void expander_set_config(uint8_t config);
__attribute__((noreturn)) void usb_uart_bridge(void);
#ifdef FD_ESP_EXTRACT
__attribute__((noreturn)) void clean_bridge(void);  /* diagnostic build only, docs/ESP32.md */
#endif
void qspi_init(void);
int install_update(const char *path);
void bootloader_fs_init(void);
void core1_entry(void);
int qspi_send(const void *src, uint32_t len, uint32_t cont);
void esp_dma_read(void *dst, uint32_t len, uint32_t *done, int async);

extern struct fd_boot_status fd_status;
extern struct dol_list_t dol_list;

extern volatile uint8_t boot_esp_ready;
extern volatile uint8_t boot_request;
extern volatile uint8_t boot_update_request;
extern volatile uint8_t force_update;
extern volatile uint8_t restore_factory;

struct net_req {
    uint32_t magic;
    uint8_t cmd, arg;
    uint8_t pad[2];
    uint32_t off, len, rest[4];
};

struct open_req {
    uint32_t magic;
    uint8_t cmd;
    uint8_t pad0[0x1b];
    char path[0x100];
    uint8_t pad1;
    uint8_t mode;
    uint8_t pad2[0x1e];
};

struct open_rep {
    uint32_t status;
    uint32_t size_lo, size_hi;
    uint8_t fd;
    uint8_t pad[0x13];
};

#define UPDATE_PATH "/bootloader/update.fpkg"

#define ESP_DOWNLOAD_MODE()   \
    do {                      \
        expander_set(7, 0);   \
        expander_set(5, 0);   \
        expander_set(0, 0);   \
        busy_wait_ms(10);     \
        expander_set(5, 1);   \
    } while (0)

#define SET_LINE1(s) strcpy(fd_status.text, s)
#define SET_LINE2(s) strcpy(fd_status.subtext, s)
extern mutex_t expander_mutex;
extern uint8_t expander_state;
extern int16_t bridge_escape;
// Bootloader app code: FAT mount, update.fpkg installer, I/O expander init, DI command table, QSPI PIO setup. Names are ours.

int connect_to_target(uint32_t higher_baudrate);
int esp_flash_start(uint32_t addr, uint32_t len, uint32_t block);
int esp_flash_write(uint32_t addr, void *data, uint32_t len);
void esp_flash_finish(void);
void loader_port_reset_target(void);

extern mutex_t expander_mutex;
extern uint8_t expander_state;

#define FPKG_MAX 16
struct fpkg_header {
    char magic[4];
    uint32_t unknown;
    uint32_t count;
    uint32_t offset[FPKG_MAX];
    uint32_t size[FPKG_MAX];
    uint8_t pad[512 - 12 - 8 * FPKG_MAX];
};

struct fim_header {
    char magic[4];
    uint32_t version;
    uint32_t chip;
    uint32_t address;
    uint32_t length;
    uint8_t slot;
    uint8_t pad[3];
    char name[64];
};

#define CHIP_RP2040 0xe48bff56
#define CHIP_ESP32 0x1c5f21b0
#define CHIP_FILE 0xa8a66268

static FATFS fs;
static DIR dir_bootloader;
static uint8_t bus_xfer_buf[512];

__attribute__((noinline)) FRESULT make_dirs(const char *path);
__attribute__((noinline)) void hexdump(const uint8_t *buf, uint32_t len);

int (*cmd_handlers[256])(void);

static const uint16_t di_dir_instructions[] = {0x3e9a, 0x209b, 0x3e1b};
extern const struct pio_program di_dir_program;
// DI bus program, raw words from the image (0x20018eb8); no .pio source yet.
static const uint16_t di_instructions[] = {
    0x309a, 0x301b, 0x2019, 0x2099, 0x4008, 0x0042, 0x3019, 0x3099, 0x5008, 0x1086, 0x309b,
    0x3019, 0x6308, 0xf321, 0x6308, 0xb142, 0x10d2, 0x100c, 0xb042, 0x6308, 0x1353, 0x100b,
};
extern const struct pio_program di_program;

static inline pio_sm_config di_dir_program_get_default_config(uint offset)
{
    pio_sm_config c = pio_get_default_sm_config();
    sm_config_set_wrap(&c, offset + 1, offset + 2);
    sm_config_set_sideset(&c, 4, false, true);
    return c;
}

int cmd_request_error(void);
int cmd_motor_stop(void);
int cmd_inquire(void);
int cmd_seek(void);
int cmd_read(void);
int bypass_enter(void);
int cmd_audio_config(void);
int cmd_fd_status(void);
int cmd_dol_list(void);

#define qspi_out_status_wrap_target 0
#define qspi_out_status_wrap 5
static const uint16_t qspi_out_status_program_instructions[] = {
    0x2011, 0x2010, 0x2090, 0x0141, 0xa0c5, 0x8020,
};
static const struct pio_program qspi_out_status_program = {
    .instructions = qspi_out_status_program_instructions,
    .length = 6,
    .origin = -1,
    .pio_version = 0,
};

static inline pio_sm_config qspi_out_status_program_get_default_config(uint offset)
{
    pio_sm_config c = pio_get_default_sm_config();
    sm_config_set_wrap(&c, offset + qspi_out_status_wrap_target, offset + qspi_out_status_wrap);
    return c;
}

#define qspi_out_wrap_target 1
#define qspi_out_wrap 3
static const uint16_t qspi_out_program_instructions[] = {
    0x2011, 0x6104, 0x2010, 0x2090,
};
static const struct pio_program qspi_out_program = {
    .instructions = qspi_out_program_instructions,
    .length = 4,
    .origin = -1,
    .pio_version = 0,
};

static inline pio_sm_config qspi_out_program_get_default_config(uint offset)
{
    pio_sm_config c = pio_get_default_sm_config();
    sm_config_set_wrap(&c, offset + qspi_out_wrap_target, offset + qspi_out_wrap);
    return c;
}

#define qspi_in_wrap_target 1
#define qspi_in_wrap 3
static const uint16_t qspi_in_program_instructions[] = {
    0x2011, 0x2090, 0x4004, 0x2010,
};
static const struct pio_program qspi_in_program = {
    .instructions = qspi_in_program_instructions,
    .length = 4,
    .origin = -1,
    .pio_version = 0,
};

static inline pio_sm_config qspi_in_program_get_default_config(uint offset)
{
    pio_sm_config c = pio_get_default_sm_config();
    sm_config_set_wrap(&c, offset + qspi_in_wrap_target, offset + qspi_in_wrap);
    return c;
}

static inline void qspi_out_program_init(PIO pio, uint sm, uint offset, uint pin)
{
    pio_sm_config c = qspi_out_program_get_default_config(offset);
    sm_config_set_out_pins(&c, pin, 4);
    pio_gpio_init(pio, pin);
    pio_gpio_init(pio, pin + 1);
    pio_gpio_init(pio, pin + 2);
    pio_gpio_init(pio, pin + 3);
    sm_config_set_out_shift(&c, false, true, 32);
    sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_TX);
    pio_sm_init(pio, sm, offset, &c);
}

static inline void qspi_out_status_program_init(PIO pio, uint sm, uint offset)
{
    pio_sm_config c = qspi_out_status_program_get_default_config(offset);
    pio_sm_init(pio, sm, offset, &c);
}

static inline void qspi_in_program_init(PIO pio, uint sm, uint offset, uint pin)
{
    pio_sm_config c = qspi_in_program_get_default_config(offset);
    sm_config_set_in_pins(&c, pin);
    sm_config_set_in_shift(&c, false, true, 32);
    sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_RX);
    pio_sm_init(pio, sm, offset, &c);
}

uint sm_qspi_in;
uint sm_qspi_in_offset;
uint sm_qspi_out;
uint sm_qspi_out_offset;
uint sm_qspi_out_status;
uint sm_qspi_out_status_offset;

void usb_uart_bridge(void);
void bypass_pins_init(void);
void esp_reset(void);
bool esp_boot_wait(void);
int fetch_update(void);
void update_and_boot(void);
void boot_direct(void);
void scan_dols(void);
int main(void);
__attribute__((noinline, noreturn)) void launch_app(uint32_t offset);
void cdc_printf(const char *fmt, ...);
DSTATUS disk_status(BYTE pdrv);
DSTATUS disk_initialize(BYTE pdrv);
DRESULT disk_read(BYTE pdrv, BYTE *buff, LBA_t sector, UINT count);
DRESULT disk_write(BYTE pdrv, const BYTE *buff, LBA_t sector, UINT count);
DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void *buff);
void bootloader_fs_init(void);
int install_update(const char *path);
__attribute__((noinline)) FRESULT make_dirs(const char *path);
__attribute__((noinline)) void esp_fast_start(void);
__attribute__((noinline)) void hexdump(const uint8_t *buf, uint32_t size);
__attribute__((noinline)) int flash_esp32(FIL *f, uint32_t off, uint32_t addr, uint32_t len, bool finish);
__attribute__((noinline)) int flash_rp2040(FIL *f, uint32_t off, uint32_t addr, uint32_t len);
__attribute__((noinline)) int install_file(FIL *f, uint32_t off, uint32_t len, const char *name);
void expander_init(void);
void expander_set_config(uint8_t config);
void expander_set(uint pin, bool on);
void __attribute__((noinline)) set_cmd_handler(int cmd, int (*handler)(void));
int di_dispatch(uint32_t a, uint32_t b, uint32_t c);
void di_dir_sm_init(uint sm, uint offset, uint pin);
void qspi_init(void);
__attribute__((noreturn)) void clean_bridge(void);

void __attribute__((noinline)) set_cmd_handler(int cmd, int (*handler)(void))
{
    cmd_handlers[cmd] = handler;
}

int di_dispatch(uint32_t a, uint32_t b, uint32_t c)
{
    int (*handler)(void) = cmd_handlers[a >> 24];
    if (handler == NULL)
        return 1;
    ((int (*)(uint32_t, uint32_t, uint32_t))handler)(a, b, c);
    return 0;
}

void di_dir_sm_init(uint sm, uint offset, uint pin)
{
    pio_sm_config c = di_dir_program_get_default_config(offset);
    pio_sm_set_consecutive_pindirs(pio0, sm, pin, 4, false);
    c.pinctrl = (c.pinctrl & ~0x7c00u) | (pin << 10);
    pio_sm_init(pio0, sm, offset, &c);
    pio_sm_set_enabled(pio0, sm, true);
}

static void __attribute__((constructor)) register_e0(void) { set_cmd_handler(DI_CMD_REQUEST_ERROR, cmd_request_error); }

static void __attribute__((constructor)) register_e3(void) { set_cmd_handler(DI_CMD_STOP_MOTOR, cmd_motor_stop); }

static void __attribute__((constructor)) register_12(void) { set_cmd_handler(DI_CMD_INQUIRY, cmd_inquire); }

static void __attribute__((constructor)) register_ab(void) { set_cmd_handler(DI_CMD_SEEK, cmd_seek); }

static void __attribute__((constructor)) register_a8(void) { set_cmd_handler(DI_CMD_READ, cmd_read); }

static void __attribute__((constructor)) register_dc(void) { set_cmd_handler(DI_CMD_BYPASS, bypass_enter); }

static void __attribute__((constructor)) register_e4(void) { set_cmd_handler(DI_CMD_AUDIO_CONFIG, cmd_audio_config); }

static void __attribute__((constructor)) register_b4(void) { set_cmd_handler(DI_CMD_FD_STATUS, cmd_fd_status); }

static void __attribute__((constructor)) register_b3(void) { set_cmd_handler(DI_CMD_DOL_LIST, cmd_dol_list); }

void qspi_init(void)
{
    busctrl_hw->priority = BUSCTRL_BUS_PRIORITY_DMA_W_BITS | BUSCTRL_BUS_PRIORITY_DMA_R_BITS;

    sm_qspi_out_offset = pio_add_program(pio1, &qspi_out_program);
    sm_qspi_out_status_offset = pio_add_program(pio1, &qspi_out_status_program);
    sm_qspi_in_offset = pio_add_program(pio1, &qspi_in_program);
    sm_qspi_out = pio_claim_unused_sm(pio1, true);
    sm_qspi_out_status = pio_claim_unused_sm(pio1, true);
    sm_qspi_in = pio_claim_unused_sm(pio1, true);

    printf("qspi_in_program offset %d\n", sm_qspi_in_offset);
    printf("qspi_out_program offset %d\n", sm_qspi_out_offset);
    printf("qspi_out_status_program offset %d\n", sm_qspi_out_status_offset);

    qspi_out_program_init(pio1, sm_qspi_out, sm_qspi_out_offset, 12);
    qspi_out_status_program_init(pio1, sm_qspi_out_status, sm_qspi_out_status_offset);
    qspi_in_program_init(pio1, sm_qspi_in, sm_qspi_in_offset, 12);
}
