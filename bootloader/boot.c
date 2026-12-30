// Boot selection, SD update copy and board initialization.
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
#include "hardware/pio.h"
#include "di.pio.h"
#include "tusb.h"
#include "ff.h"
#include "bootloader.h"

#define REQ_MAGIC ESP_REQ_MAGIC

__attribute__((noreturn)) void usb_uart_bridge(void);
#ifdef FD_ESP_EXTRACT
__attribute__((noreturn)) void clean_bridge(void);  /* diagnostic build only, docs/ESP32.md */
#endif

struct fd_boot_status fd_status = {"FDST"};
struct dol_list_t dol_list = {"FDST"};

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

// Export the generated descriptors to app_d.c while preserving the bootloader's
// original .rodata order. pioasm makes both descriptors file-local.
extern const struct pio_program boot_di_dir_program __attribute__((alias("di_dir_program")));
extern const struct pio_program boot_di_program __attribute__((alias("di_program")));

void usb_uart_bridge(void)
{
    while (!tud_cdc_write_char(6))
        ;
    expander_set(7, 0);
    expander_set(5, 0);
    expander_set(0, 0);
    gpio_set_function(16, GPIO_FUNC_UART);
    gpio_set_function(17, GPIO_FUNC_UART);
    uart_init(uart0, 115200);
    uart_set_hw_flow(uart0, false, false);
    uart_set_format(uart0, 8, 1, UART_PARITY_NONE);
    uart_set_fifo_enabled(uart0, false);
    busy_wait_ms(10);
    expander_set(5, 1);
    for (;;) {
        if (tud_cdc_available()) {
            uart_putc(uart0, tud_cdc_read_char());
        }
        if (uart_is_readable(uart0)) {
            tud_cdc_write_char(uart_getc(uart0));
            tud_cdc_write_flush();
        }
    }
}

// All pins to inputs with the activity pin driving expander pin 4; nothing in the image calls it.
void bypass_pins_init(void)
{
    gpio_set_dir(0, GPIO_IN);
    gpio_set_dir(1, GPIO_IN);
    gpio_set_dir(2, GPIO_IN);
    gpio_set_dir(3, GPIO_IN);
    gpio_set_dir(4, GPIO_IN);
    gpio_set_dir(5, GPIO_IN);
    gpio_set_dir(6, GPIO_IN);
    gpio_set_dir(7, GPIO_IN);
    gpio_set_dir(27, GPIO_IN);
    gpio_set_dir(28, GPIO_IN);
    gpio_set_dir(20, GPIO_IN);
    gpio_set_dir(25, GPIO_IN);
    gpio_set_dir(17, GPIO_IN);
    gpio_set_dir(21, GPIO_IN);
    gpio_set_dir(23, GPIO_IN);
    gpio_set_dir(22, GPIO_IN);
    gpio_set_dir(24, GPIO_IN);
    gpio_set_dir(29, GPIO_IN);
    gpio_set_dir(25, GPIO_IN);
    gpio_set_dir(17, GPIO_IN);
    gpio_set_dir(21, GPIO_IN);
    gpio_set_dir(23, GPIO_IN);
    gpio_set_function(0, GPIO_FUNC_SIO);
    gpio_set_function(1, GPIO_FUNC_SIO);
    gpio_set_function(2, GPIO_FUNC_SIO);
    gpio_set_function(3, GPIO_FUNC_SIO);
    gpio_set_function(4, GPIO_FUNC_SIO);
    gpio_set_function(5, GPIO_FUNC_SIO);
    gpio_set_function(6, GPIO_FUNC_SIO);
    gpio_set_function(7, GPIO_FUNC_SIO);
    gpio_set_function(27, GPIO_FUNC_SIO);
    gpio_set_function(28, GPIO_FUNC_SIO);
    gpio_set_function(21, GPIO_FUNC_SIO);
    gpio_set_function(25, GPIO_FUNC_SIO);
    gpio_set_function(22, GPIO_FUNC_SIO);
    gpio_set_function(24, GPIO_FUNC_SIO);
    gpio_set_function(29, GPIO_FUNC_SIO);
    i2c_init(i2c1, 400000);
    gpio_set_function(18, GPIO_FUNC_I2C);
    gpio_set_function(19, GPIO_FUNC_I2C);
    gpio_pull_up(18);
    gpio_pull_up(19);
    gpio_init(26);
    gpio_set_dir(26, GPIO_IN);
    gpio_pull_up(26);
    expander_init();
    expander_set(7, 0);
    expander_set(5, 0);
    expander_set(0, 1);
    expander_set(1, 0);
    expander_set_config(0x5c);
    for (;;)
        expander_set(4, gpio_get(26));
}

void esp_reset(void)
{
    expander_set(7, 0);
    expander_set(5, 0);
    expander_set(0, 1);
    busy_wait_ms(10);
    expander_set(5, 1);
    busy_wait_ms(10);
    expander_set(7, 1);
}

// Returns true when the ESP32 did not announce itself within 4 s.
bool esp_boot_wait(void)
{
    gpio_set_function(13, GPIO_FUNC_UART);
    uart_init(uart0, 115200);
    uart_set_hw_flow(uart0, false, false);
    uart_set_format(uart0, 8, 1, UART_PARITY_NONE);
    uart_set_fifo_enabled(uart0, false);
    absolute_time_t t = make_timeout_time_ms(4000);
    while (to_us_since_boot(get_absolute_time()) < to_us_since_boot(t)) {
        if (uart_is_readable(uart0) && uart_getc(uart0) == 'e') {
            puts("esp booted!");
            return false;
        }
    }
    puts("esp boot timeout");
    return true;
}

// 0: new update.fpkg stored; 1: not on the SD card; 2: empty; negative: link or write error.
int fetch_update(void)
{
    puts("Opening SD card /update.fpkg");
    struct fd_file_reply rep;
    uint8_t buf[0x1000];
    {
        struct open_req q;
        q.magic = REQ_MAGIC;
        q.cmd = IPC_OPEN;
        strncpy(q.path, "/update.fpkg", 0xff);
        q.path[0xff] = 0;
        q.mode = 4;
        if (qspi_send(&q, sizeof(q), 0) != 0) {
            puts("Unable to send open command");
            return -1;
        }
        q.magic = REQ_MAGIC;
        q.cmd = IPC_STATUS;
        if (__builtin_expect_with_probability((qspi_send(&q, 0x20, sizeof(rep)) == 0), 1, 0.75)) {
            uint32_t n, got = 0;
            do {
                n = 0;
                esp_dma_read((uint8_t *)&rep + got, 0x20 - got, &n, 0);
                got += n;
            } while (got < 0x20);
        }
        if (__builtin_expect_with_probability((rep.result != 0), 1, 0.25)) {
            puts("Could not open SD card /update.fpkg, skipping");
            return 1;
        }
    }

    uint8_t fd = rep.handle;
    uint32_t remaining = rep.size;
    fd_status.show_video = 1;
    fd_status.show_progress_bar = 1;
    printf("Update size: %d\n", (int)remaining);
    if (!remaining)
        return 2;
    FIL fil;

    int opened = false;
    do {
        UINT bw;
        struct net_req r;
        r.magic = REQ_MAGIC;
        r.cmd = IPC_READ;
        r.off = rep.size - remaining;
        uint32_t chunk = remaining;
        if (chunk > sizeof(buf))
            chunk = sizeof(buf);
        r.len = chunk;
        r.arg = fd;
        if (__builtin_expect_with_probability((qspi_send(&r, sizeof(r), chunk) == 0), 1, 0.65)) {
            uint32_t n, got = 0;
            while (got < chunk) {
                n = 0;
                esp_dma_read(buf + got, chunk - got, &n, 0);
                got += n;
            }
        }
        // Keep the firmware's zero test. Without this compiler barrier GCC
        // folds the two-valued flag into an equivalent comparison with one.
        __asm__ ("" : "+X"(opened));
        fd_status.progress = __builtin_bswap16((uint16_t)((1000 * r.off) / rep.size));
        if (likely(!opened)) {
            puts("Opening local FAT " UPDATE_PATH);
            if (f_open(&fil, UPDATE_PATH, FA_CREATE_ALWAYS | FA_WRITE) != FR_OK) {
                puts("Could not open local FAT " UPDATE_PATH ", skipping");
                return -2;
            }
        }
        if (f_write(&fil, buf, r.len, &bw) != FR_OK || r.len > bw) {
            puts("Unable to write " UPDATE_PATH);
            f_close(&fil);
            return -3;
        }
        opened = true;
        remaining -= r.len;
    } while (remaining);
    f_close(&fil);
    {
        struct net_req r;
        r.magic = REQ_MAGIC;
        r.cmd = IPC_CLOSE;
        r.arg = fd;
        qspi_send(&r, sizeof(r), 0);
    }
    return 0;
}

// Update the ESP32 from the SD card or the local FAT, then hand off to the main firmware.
void update_and_boot(void)
{
    // Branch hints reproduce the firmware layout.
    bool empty_package;

    qspi_init();
    SET_LINE1("Waiting for ESP Boot...");
    if (esp_boot_wait())
        goto recover;

    gpio_set_function(13, GPIO_FUNC_PIO1);
    SET_LINE1("Preparing SD card updates");
    empty_package = fetch_update() == 2;
    SET_LINE1("Resetting ESP32");
    expander_set(7, 0);
    expander_set(5, 0);
    expander_set(0, 0);
    busy_wait_ms(10);
    // Keep the flag live across reset. Otherwise GCC sinks the comparison
    // into the common success path at the end of this function.
    __asm__ ("" : : "r"(empty_package));
    expander_set(5, 1);
    SET_LINE1("Performing update");
    if (unlikely(install_update(UPDATE_PATH) != 0)) {
        SET_LINE1("Update FAILED, replace update.fpkg or do USB recovery");
    } else {
        SET_LINE1("Update complete, press START");
        f_unlink("/forceupdate");
        f_unlink("/forceupdate.txt");
    }
    goto report;

recover:
    SET_LINE2("Attempting ESP reflash");
    SET_LINE1("Preparing SD card updates");
    SET_LINE1("Resetting ESP32");
    ESP_DOWNLOAD_MODE();
    SET_LINE1("Performing update");
    if (__builtin_expect_with_probability(install_update(UPDATE_PATH) != 0, 1, 0.3)) {
        SET_LINE1("Update FAILED, replace update.fpkg or do USB recovery");
        goto recovery_done;
    }
    SET_LINE1("ESP programmed, rebooting");
    busy_wait_ms(100);
    gpio_set_function(13, GPIO_FUNC_PIO1);
    expander_set(5, 0);
    busy_wait_ms(100);
    while (uart_is_readable(uart0))
        (void)uart_getc(uart0);
    busy_wait_ms(100);
    esp_reset();
    busy_wait_ms(4000);
    SET_LINE1("Preparing SD card updates");
    if (esp_boot_wait()) {
        SET_LINE1("ESP boot FAILURE, do USB recovery");
        goto recovery_done;
    }
    goto resume;

recovery_done:
    fd_status.progress = 0xffff;
    goto report_install;

report:
    fd_status.progress = 0xffff;
    if (likely(empty_package)) {
        tud_cdc_write_char(0x14);
        goto boot;
    }
report_install:
    tud_cdc_write_char(0x15);
boot:
    cdc_printf("Booting main firmware...\n");
    busy_wait_ms(10);
    esp_reset();
    while (!boot_esp_ready)
        ;
    SET_LINE2("Main application handoff triggered");
    multicore_reset_core1();
    watchdog_enable(0x7fffff, 0);
    launch_app(0x80000);

resume:
    gpio_set_function(13, GPIO_FUNC_PIO1);
    busy_wait_ms(100);
    int rc = fetch_update();
    if (__builtin_expect_with_probability(rc == 0, 1, 0.3)) {
        SET_LINE1("Resetting ESP32");
        ESP_DOWNLOAD_MODE();
        SET_LINE1("Performing update");
        if (install_update(UPDATE_PATH) != 0) {
            SET_LINE1("Update FAILED, replace update.fpkg or do USB recovery");
        } else {
            SET_LINE1("Update complete, press START");
            f_unlink("/forceupdate");
            f_unlink("/forceupdate.txt");
        }
        goto recovery_done;
    }
    empty_package = rc == 2;
    SET_LINE1("Update complete, press START");
    f_unlink("/forceupdate");
    f_unlink("/forceupdate.txt");
    goto report;
}

void boot_direct(void)
{
    busy_wait_ms(100);
    puts("Directly booting firmware...");
    multicore_reset_core1();
    watchdog_enable(0x7fffff, 0);
    launch_app(0x80000);
}

void scan_dols(void)
{
    FILINFO fno;
    DIR dir;
    if (f_opendir(&dir, "/") != FR_OK)
        return;
    int n = 0;
    for (int tries = 100; tries != 0; tries--) {
        if (f_readdir(&dir, &fno) != FR_OK)
            break;
        uint8_t attr = fno.fattrib & (AM_DIR | AM_HID);
        if (unlikely(0 != attr))
            continue;
        size_t len = strlen(fno.fname);
        if (len > 4 && fno.fname[len - 4] == '.' && (fno.fname[len - 3] & ~0x20) == 'D' &&
            (fno.fname[len - 2] & ~0x20) == 'O' && (fno.fname[len - 1] & ~0x20) == 'L') {
            strncpy(dol_list.name[n], fno.fname, 0x28);
            dol_list.name[n][0x27] = attr;
            if (unlikely(++n > 7))
                break;
        }
    }
    f_closedir(&dir);
}

int main(void)
{
    *(volatile uint32_t *)(PADS_BANK0_BASE + 0x7c) = 0;
    *(volatile uint32_t *)(PADS_BANK0_BASE + 0x80) = 0;
    gpio_set_function(0, GPIO_FUNC_PIO0);
    gpio_set_function(1, GPIO_FUNC_PIO0);
    gpio_set_function(2, GPIO_FUNC_PIO0);
    gpio_set_function(3, GPIO_FUNC_PIO0);
    gpio_set_function(4, GPIO_FUNC_PIO0);
    gpio_set_function(5, GPIO_FUNC_PIO0);
    gpio_set_function(6, GPIO_FUNC_PIO0);
    gpio_set_function(7, GPIO_FUNC_PIO0);
    for (int i = 0; i < 8; i++)
        pads_bank0_hw->io[i] |= 0xf;

    gpio_init(27);
    gpio_set_dir(27, GPIO_IN);
    gpio_init(28);
    gpio_put(28, 1);
    gpio_set_dir(28, GPIO_OUT);
    gpio_init(12);
    gpio_init(13);
    gpio_init(14);
    gpio_init(15);
    gpio_init(20);
    gpio_put(20, 1);
    gpio_set_dir(20, GPIO_OUT);
    gpio_init(25);
    gpio_set_dir(25, GPIO_IN);
    gpio_init(17);
    gpio_set_dir(17, GPIO_IN);
    gpio_pull_up(17);
    gpio_init(21);
    gpio_set_dir(21, GPIO_IN);
    gpio_init(23);
    gpio_put(23, 0);
    gpio_set_dir(23, GPIO_OUT);

    i2c_init(i2c1, 400000);
    gpio_set_function(18, GPIO_FUNC_I2C);
    gpio_set_function(19, GPIO_FUNC_I2C);
    gpio_pull_up(18);
    gpio_pull_up(19);

    gpio_init(29);
    gpio_put(29, 0);
    gpio_set_dir(29, GPIO_OUT);
    gpio_init(26);
    gpio_set_dir(26, GPIO_IN);
    gpio_pull_up(26);

    expander_init();
    expander_set(7, 0);
    expander_set(6, 0);
    expander_set(2, 1);
    expander_set(4, 0);
    expander_set(1, 1);
    expander_set(5, 0);
    expander_set(0, 1);
    expander_set_config(8);

    multicore_launch_core1_with_stack(core1_entry, malloc(0x2800), 0x2800);
    stdio_usb_init();
    puts("BOOTED");
    fd_status.show_progress_bar = 0;
    SET_LINE1("ESP Startup...");
    esp_reset();
    puts("Mounting local filesystem");
    bootloader_fs_init();
    if (f_stat("/forceupdate", NULL) == FR_OK)
        force_update = 1;
    if (f_stat("/forceupdate.txt", NULL) == FR_OK)
        force_update = 1;
    if (f_stat("/factory", NULL) == FR_OK)
        restore_factory = 1;
    if (!force_update)
        scan_dols();
    for (;;) {
        if (stdio_usb_connected()) {
            uint8_t c = 0x13;
            tud_cdc_n_write(0, &c, 1);
            if (tud_cdc_n_read(0, &c, 1)) {
                if (c == 0x12)
                    usb_uart_bridge();
#ifdef FD_ESP_EXTRACT
                if (c == 0x11)
                    clean_bridge();
#endif
                if (c == 0x13)
                    update_and_boot();
            }
        }
        if (boot_update_request)
            update_and_boot();
        if (boot_request)
            boot_direct();
    }
}

#ifdef FD_ESP_EXTRACT
// Diagnostic build only (-DFD_ESP_EXTRACT, docs/ESP32.md). Not in the stock firmware; the
// default build is byte-identical to the original. Like usb_uart_bridge, this drops the ESP32
// into ROM download mode (boot/IO0 low, release reset) and bridges USB<->UART, but passes every
// byte through verbatim -- no bridge_escape '\r' injection -- so esptool/espefuse's binary SLIP
// protocol survives. Lets a host drive the ESP32 ROM through the FlippyDrive's USB.
__attribute__((noreturn)) void clean_bridge(void)
{
    expander_set(7, false);
    expander_set(5, false);
    expander_set(0, false);
    gpio_set_function(16, GPIO_FUNC_UART);
    gpio_set_function(17, GPIO_FUNC_UART);
    uart_init(uart0, 115200);
    uart_set_format(uart0, 8, 1, UART_PARITY_NONE);
    uart_set_fifo_enabled(uart0, false);
    busy_wait_ms(10);
    expander_set(5, true);
    for (;;) {
        uint8_t c;
        if (tud_cdc_n_available(0) && tud_cdc_n_read(0, &c, 1))
            uart_putc_raw(uart0, c);
        if (uart_is_readable(uart0)) {
            c = uart_getc(uart0);
            tud_cdc_n_write(0, &c, 1);
            tud_cdc_n_write_flush(0);
        }
    }
}
#endif
