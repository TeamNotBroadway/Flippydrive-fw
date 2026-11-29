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
// Bootloader app code: USB-CDC to UART bridge, FatFs flash diskio, I/O expander. Names are ours.

__attribute__((section(".mutex_array"))) mutex_t expander_mutex;
uint8_t expander_state;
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

extern int (*cmd_handlers[256])(void);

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

extern uint sm_qspi_in;
extern uint sm_qspi_in_offset;
extern uint sm_qspi_out;
extern uint sm_qspi_out_offset;
extern uint sm_qspi_out_status;
extern uint sm_qspi_out_status_offset;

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

__attribute__((noinline)) FRESULT make_dirs(const char *path)
{
    char acc[256];
    DIR dir;
    char tmp[256];
    acc[0] = 0;
    strncpy(tmp, path, 255);
    tmp[255] = 0;
    char *tok = strtok(tmp, "/\\");
    if (unlikely(!tok))
        return FR_OK;
    do {
        size_t n = strlen(acc);
        acc[n] = '/';
        strcpy(acc + n + 1, tok);
        FRESULT res = f_opendir(&dir, acc);
        if (unlikely(res == FR_OK)) {
            f_closedir(&dir);
        } else if (unlikely(res == FR_NO_PATH)) {
            res = f_mkdir(acc);
            if (unlikely(res != FR_OK))
                return res;
        } else {
            return res;
        }
        tok = strtok(NULL, "/\\");
    } while (tok);
    return FR_OK;
}

__attribute__((noinline)) void esp_fast_start(void)
{
    puts("Starting ESP FAST");
    connect_to_target(921600);
}

__attribute__((noinline)) void hexdump(const uint8_t *buf, uint32_t size)
{
    char ascii[17];
    uint32_t i, j;
    ascii[16] = '\0';
    for (i = 0; i < size; ++i) {
        cdc_printf("%02X ", buf[i]);
        if (buf[i] >= ' ' && buf[i] <= '~')
            ascii[i % 16] = buf[i];
        else
            ascii[i % 16] = '.';
        if ((i + 1) % 8 == 0 || i + 1 == size) {
            cdc_printf(" ");
            if ((i + 1) % 16 == 0) {
                cdc_printf("|  %s \n", ascii);
            } else if (i + 1 == size) {
                ascii[(i + 1) % 16] = '\0';
                if ((i + 1) % 16 <= 8)
                    cdc_printf(" ");
                for (j = (i + 1) % 16; j < 16; ++j)
                    cdc_printf("   ");
                cdc_printf("|  %s \n", ascii);
            }
        }
    }
}

__attribute__((noinline)) int flash_esp32(FIL *f, uint32_t off, uint32_t addr, uint32_t len, bool finish)
{
    if (len == 0)
        return -1;
    if (len & 0x1ff)
        return -2;
    uint res = f_lseek(f, off + 0x200);
    if (__builtin_expect(!!(unlikely(res)), 0))
        return res;
    { __typeof__(1) t772 = 1; fd_status.show_progress_bar = t772; }
    { __typeof__(0) t761 = 0; fd_status.progress = t761; }
    strcpy(fd_status.text, "Erasing ESP32");
    { __typeof__(esp_flash_start(addr, len, 0x200)) t954 = esp_flash_start(addr, len, 0x200); res = t954; }
    if (unlikely(res))
        return res;
    strcpy(fd_status.text, "Programming ESP32");
    int blocks = len >> 9;
    int32_t end = blocks * 1000;
    uint progress = 0;
    do {
        UINT br;
        { __typeof__(f_read(f, bus_xfer_buf, 0x200, &br)) t144 = f_read(f, bus_xfer_buf, 0x200, &br); res = t144; }
        if (likely(unlikely(res))) {
            cdc_printf("Read ESP32 ERROR %d\n", (uint32_t)res);
            return res;
        }
        if (0 == br)
            break;
        { __typeof__(__builtin_bswap16(progress / blocks)) t553 = __builtin_bswap16(progress / blocks); fd_status.progress = t553; }
        { __typeof__(esp_flash_write(addr, bus_xfer_buf, 0x200)) t924 = esp_flash_write(addr, bus_xfer_buf, 0x200); res = t924; }
        if (__builtin_expect(!!(likely(unlikely(res))), 0)) {
            cdc_printf("Write ESP32 ERROR\n");
            return res;
        }
        progress += 1000;
        addr += 0x200;
    } while (end != progress);
    strcpy(fd_status.text, "ESP32 Programmed");
    if (__builtin_expect(!!(likely(finish)), 1)) {
        esp_flash_finish();
        loader_port_reset_target();
    }
    return 0;
}

__attribute__((noinline)) int flash_rp2040(FIL *f, uint32_t off, uint32_t addr, uint32_t len)
{
    if (0 == len)
        return 1;
    if (len & 0x1ff)
        return 2;
    uint32_t ret = f_lseek(f, 0x200 + off);
    if (ret)
        return ret;
    unsigned flash_off = addr - XIP_BASE;
    uint32_t blocks = len >> 9;
    fd_status.show_progress_bar = 1;
    fd_status.progress = 0;
    strcpy(fd_status.text, "Erasing RP2040");
    uint progress = 0;
    cdc_printf("Clearing from +%x\n", flash_off);
    flash_range_erase(flash_off, (len + 0xfff) & ~0xfffu);
    strcpy(fd_status.text, "Programming RP2040");
    uint32_t end = 1000 * blocks;
    do {
        UINT br;
        ret = f_read(f, bus_xfer_buf, 0x200, &br);
        if (ret)
            goto fail;
        if (br != 0x200) {
            ret = 0;
            goto fail;
        }
        fd_status.progress = __builtin_bswap16(progress / blocks);
        flash_range_program(flash_off, bus_xfer_buf, 0x200);
        progress += 1000;
        flash_off += 0x200;
    } while ((progress != end) & 0xFFFFFFFFu);
    return 0;
fail:
    printf("Unable to read update file during 2040 programming %d\n", (int)ret);
    return ret;
}

__attribute__((noinline)) int install_file(FIL *f, uint32_t off, uint32_t len, const char *name)
{
    FIL out;
    if (len == 0)
        return 1;
    uint32_t res = f_open(&out, name, FA_CREATE_ALWAYS | FA_WRITE);
    if (unlikely(0 != res))
        return res;
    res = f_lseek(f, off + 0x200);
    if (res != 0) {
        f_close(&out);
        return res;
    }
    fd_status.show_progress_bar = 1;
    fd_status.progress = 0;
    strcpy(fd_status.text, "Updating Files...");
    uint32_t pos = 0;
    do {
        UINT n = len - pos;
        UINT br, bw;
        if (unlikely(n > 0x200))
            n = 0x200;
        res = f_read(f, bus_xfer_buf, n, &br);
        if (res) {
            printf("Unable to read update file during FAT programming %d\n", (int32_t)res);
            f_close(&out);
            return res;
        }
        fd_status.progress = __builtin_bswap16(pos * 1000 / len);
        res = f_write(&out, bus_xfer_buf, br, &bw);
        if (unlikely(res || bw != br)) {
            printf("Unable to write Flash file during FAT programming %d\n", res);
            f_close(&out);
            return res;
        }
        pos += bw;
    } while (pos < len);
    f_close(&out);
    return 0;
}

void expander_init(void)
{
    mutex_enter_blocking(&expander_mutex);
    uint8_t buf[2] = {3, 0xff};
    expander_state = 0;
    i2c_write_blocking(i2c1, 0x20, buf, 2, false);
    buf[0] = 2;
    buf[1] = 0;
    i2c_write_blocking(i2c1, 0x20, buf, 2, false);
    buf[0] = 1;
    buf[1] = expander_state;
    i2c_write_blocking(i2c1, 0x20, buf, 2, false);
    mutex_exit(&expander_mutex);
}

void expander_set_config(uint8_t config)
{
    mutex_enter_blocking(&expander_mutex);
    uint8_t buf[2] = {3, config};
    i2c_write_blocking(i2c1, 0x20, buf, 2, false);
    mutex_exit(&expander_mutex);
}
