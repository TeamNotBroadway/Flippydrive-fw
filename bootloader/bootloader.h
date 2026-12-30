#ifndef BOOTLOADER_H
#define BOOTLOADER_H
#include <stdbool.h>
#include <stdint.h>

#include "../main-ode/flippy.h"
/* Branch hints the permuter found; they reproduce the original block layout. */
#define likely(x) __builtin_expect(!!(x), 1)
#define unlikely(x) __builtin_expect(!!(x), 0)

// Boot status block read by 0xB4; the core 1 task also sends it to the ESP32.
extern struct fd_boot_status fd_status;

// DI command 0xB3 transfers 88 words, including padding to the next 32-byte boundary.
struct dol_list_t {
    char magic[4];
    char name[8][0x28];
    uint8_t pad[28];
} __attribute__((aligned(4)));
_Static_assert(sizeof(struct dol_list_t) == 0x160, "unexpected DI DOL list size");
extern struct dol_list_t dol_list;

// Formats into a buffer and writes it to USB CDC 0; the DI and update paths log through it.
void cdc_printf(const char *fmt, ...);

// Shared between the boot loop and the drive worker on core 1.
extern volatile uint8_t boot_esp_ready;
extern volatile uint8_t boot_request;
extern volatile uint8_t boot_update_request;
extern volatile uint8_t force_update;
extern volatile uint8_t restore_factory;
void core1_entry(void);
void bypass_pins_init(void);
void launch_app(uint32_t offset) __attribute__((noreturn));

void expander_init(void);
void expander_set_config(uint8_t config);
void expander_set(uint8_t pin, bool on);
void qspi_init(void);
int qspi_send(const void *src, uint32_t len, uint32_t cont);
void esp_dma_read(void *dst, uint32_t len, uint32_t *done, int async);
void bootloader_fs_init(void);
int install_update(const char *path);

#endif
