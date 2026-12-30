// Copy or program one update entry at a time using a sector-sized buffer.
#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "hardware/flash.h"
#include "hardware/i2c.h"
#include "update.h"
#include "expander.h"
#include "esp_port.h"

__attribute__((section(".mutex_array"))) mutex_t expander_mutex;
uint8_t expander_state;
static uint8_t bus_xfer_buf[512];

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
    if (!len)
        return -1;
    if (len & 0x1ff)
        return -2;
    uint res = f_lseek(f, off + 0x200);
    if (res)
        return res;
    fd_status.show_progress_bar = 1;
    fd_status.progress = 0;
    strcpy(fd_status.text, "Erasing ESP32");
    res = esp_flash_start(addr, len, 0x200);
    if (res)
        return res;
    uint blocks = len >> 9;
    strcpy(fd_status.text, "Programming ESP32");
    for (uint block = 0; block < blocks; block++) {
        UINT br;
        res = f_read(f, bus_xfer_buf, 0x200, &br);
        if (res) {
            cdc_printf("Read ESP32 ERROR %d\n", (int)res);
            return res;
        }
        if (!br)
            break;
        fd_status.progress = __builtin_bswap16(block * 1000 / blocks);
        res = esp_flash_write(addr + block * 0x200, bus_xfer_buf, 0x200);
        if (res) {
            cdc_printf("Write ESP32 ERROR\n");
            return res;
        }
    }
    strcpy(fd_status.text, "ESP32 Programmed");
    if (finish) {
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
    } while ((progress != end) & 0xFFFFFFFFu);  // No-op mask preserves GCC's loop rotation.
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
    FRESULT res = f_open(&out, name, FA_CREATE_ALWAYS | FA_WRITE);
    if (res != FR_OK)
        return res;
    res = f_lseek(f, off + 0x200);
    if (res != FR_OK) {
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
        // Both I/O error hints reproduce the original register allocation.
        if (__builtin_expect_with_probability(res != FR_OK, 0, 0.99)) {
            printf("Unable to read update file during FAT programming %d\n", res);
            f_close(&out);
            return res;
        }
        fd_status.progress = __builtin_bswap16(pos * 1000 / len);
        res = f_write(&out, bus_xfer_buf, br, &bw);
        if (__builtin_expect_with_probability(res != FR_OK || bw != br, 0, 0.99)) {
            printf("Unable to write Flash file during FAT programming %d\n", res);
            f_close(&out);
            return res;
        }
        pos += br;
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
