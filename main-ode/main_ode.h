#pragma once
#include "pico/mutex.h"
#include "flippy.h"

// These branch hints reproduce the release block order.
#define likely(x) __builtin_expect(!!(x), 1)
#define unlikely(x) __builtin_expect(!!(x), 0)

// Drive interface and bus ownership.
extern mutex_t bus_mutex;
extern volatile bool bus_released;
extern di_handler_t *cmd_handlers[256];
void set_cmd_handler(int cmd, di_handler_t *handler);
void io_reset_bus_pins(void);
void di_error(uint32_t status);
void di_blocking_recv(uint32_t len, uint32_t offset);

// diskio.c
int mount_fat(void);

// audio.c
void audio_process_buffers(void);
int audio_poll(void);
void gc_adpcm_reset(void);
void adpcm_decode(const uint8_t *src, uint32_t *dst, uint32_t len);

// Audio buffering, the QSPI link and DI worker.
void __not_in_flash_func(audio_init_buffer_status)(void);
void __not_in_flash_func(audio_set_buffer_status)(uint8_t buf, uint8_t state);
void qspi_init(void);
void di_worker(void);
void __not_in_flash_func(id_bitmap_set)(uint32_t idx, int value);
bool __not_in_flash_func(id_bitmap_test)(uint8_t idx);

// Link to the ESP32 (QSPI on PIO1) and the receive ring it fills.
struct esp_rx_buf {
    uint8_t data[0x2d000];
    uint32_t base;
    uint32_t wr;
    uint32_t rd;
    uint8_t active;
    volatile uint8_t split;  // reduce the maximum cache window by 0x8000
};
extern struct esp_rx_buf data_from_esp __attribute__((aligned(8)));
extern mutex_t link_mutex;
extern mutex_t qspi_flash_mutex;
void qspi_abort_rx(void);
void esp_dma_wait(void);
int qspi_tx_data(const void *src, uint32_t len, uint32_t cont);
void qspi_rx_data(void *dst, uint32_t len, uint32_t *done, int async);
extern volatile int aud_running;

// The constructors in di_init.c and audio.c populate the command table.
// Priority 101 places them after newlib's register_fini and before frame_dummy.
// Their relative order is known but the original priority is not recoverable.
#define FD_CTOR_PRIORITY 101
di_handler_t cmd_wkf, cmd_ipc, cmd_audio_stream, cmd_audio_status;

#define REGISTER_CMD(cmd, fn)                                                       \
    static void __attribute__((constructor(FD_CTOR_PRIORITY))) register_##fn(void) \
    {                                                                               \
        set_cmd_handler(cmd, fn);                                                   \
    }
