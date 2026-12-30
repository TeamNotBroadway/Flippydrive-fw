// Internal FAT mount and FPK1 update installation.
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include "pico/stdlib.h"
#include "update.h"

#define FPKG_MAX 16
struct fpkg_header {
    char magic[4];
    uint32_t version;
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
    uint8_t type_hi[3];
    char name[64];
    char version_text[16];
    uint8_t md5[16];
    uint8_t reserved[392];
};

#define CHIP_RP2040 0xe48bff56
#define CHIP_ESP32 0x1c5f21b0
#define CHIP_FILE 0xa8a66268

_Static_assert(sizeof(struct fpkg_header) == 512, "FPK1 header consumes one sector");
_Static_assert(sizeof(struct fim_header) == 512, "FIM1 header consumes one sector");
_Static_assert(offsetof(struct fim_header, md5) == 0x68, "FIM1 payload digest");

static FATFS fs;
static DIR dir_bootloader __attribute__((aligned(4)));

void bootloader_fs_init(void)
{
    puts("Mounting internal FAT");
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
    puts("Creating bootloader paths");
    res = make_dirs("/bootloader");
    if (res != FR_OK) {
        printf("Could not create bootloader install dirs %d\n", res);
        for (;;)
            sleep_ms(10);
    }
    res = f_opendir(&dir_bootloader, "/bootloader");
    if (res != FR_OK) {
        puts("Could not open bootloader dir");
        for (;;)
            sleep_ms(10);
    }
    puts("Created bootloader paths");
}

int install_update(const char *path)
{
    union {
        uint8_t raw[512];
        struct fim_header image;
        uint32_t magic;
    } buf;
    FIL f;
    struct fpkg_header hdr;
    fd_status.show_video = 1;
    fd_status.show_progress_bar = 1;
    fd_status.progress = 0;
    cdc_printf("Installing update %s\n", path);
    UINT br;
    if (f_open(&f, path, FA_READ))
        return 1;
    f_read(&f, buf.raw, 0x200, &br);  /* result ignored, as in the original (0x20001004) */
    if (br != 0x200)
        return 1;
    memcpy(&hdr, buf.raw, br);
    hexdump((uint8_t *)&hdr, br);
    uint32_t count = hdr.count;
    cdc_printf("Update contains %d parts\n", count);
    esp_fast_start();
    for (int i = 0; (uint32_t)i < count; i++) {
        uint32_t len = hdr.size[i];
        struct fim_header *img = &buf.image;
        cdc_printf("DEBUG image_length = 0x%x\n", len);
        if (len == 0)
            continue;
        if (len > 0x1000000) {
            cdc_printf("ERROR image size too large\n");
            return 1;
        }
        uint off = hdr.offset[i];
        cdc_printf("DEBUG image_offset = 0x%x\n", off);
        unsigned res = f_lseek(&f, off);
        if (res) {
            cdc_printf("img bad seek %d\n", res);
            return 1;
        }
        res = f_read(&f, buf.raw, 0x200, NULL);
        if (0 != res) {
            cdc_printf("img bad first read\n");
            return 1;
        }
        cdc_printf("DEBUG IMG: magic = %.4s\n", img->magic);
        cdc_printf("DEBUG IMG: version_num = %08x\n", img->version);
        cdc_printf("DEBUG IMG: slot = %d\n", img->slot);
        cdc_printf("DEBUG IMG: chip = %08x\n", img->chip);
        cdc_printf("DEBUG IMG: address = %08x\n", img->address);
        cdc_printf("DEBUG IMG: length = %08x\n", img->length);
        cdc_printf("DEBUG IMG: name = %s\n", img->name);
        strncpy(fd_status.subtext, img->name, 63);
        fd_status.subtext[63] = 0;
        if (buf.magic != 0x314d4946) {
            puts("Invalid flash image segment!");
            continue;
        }
        if (CHIP_RP2040 == img->chip) {
            cdc_printf("Installing RP2040: %s\n", img->name);
            flash_rp2040(&f, off, img->address, img->length);
        } else if (img->chip == CHIP_ESP32) {
            cdc_printf("Installing ESP32: %s\n", img->name);
            res = flash_esp32(&f, off, img->address, img->length, false);
            if (0 != res) {
                cdc_printf("ESP flash failure %d\n", (uint32_t)res);
                return 1;
            }
        } else if (CHIP_FILE == img->chip) {
            cdc_printf("Installing FILE: %s\n", img->name);
            res = install_file(&f, off, img->length, img->name);
            if (res != 0) {
                cdc_printf("File copy failure %d\n", res);
                return 1;
            }
        }
        cdc_printf("Installed %s\n", img->name);
    }
    f_close(&f);
    return 0;
}
