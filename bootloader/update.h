#pragma once
#include "bootloader.h"
#include "ff.h"

FRESULT make_dirs(const char *path);
void esp_fast_start(void);
void hexdump(const uint8_t *buf, uint32_t size);
int flash_esp32(FIL *f, uint32_t off, uint32_t addr, uint32_t len, bool finish);
int flash_rp2040(FIL *f, uint32_t off, uint32_t addr, uint32_t len);
int install_file(FIL *f, uint32_t off, uint32_t len, const char *name);
