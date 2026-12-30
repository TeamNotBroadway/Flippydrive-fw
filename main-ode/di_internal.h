#pragma once
#include "pico/stdlib.h"
#include "pico/sem.h"
#include "hardware/pio.h"
#include "ff.h"
#include "main_ode.h"

#define DI_PIN_BRK 21
#define DI_PIN_RESET 26
#define DI_PIN_DIR 27
#define DI_PIN_DSTRB 28

// The receive DMA channel and the drive state machines share PIO0.
extern uint sm_di, sm_di_offset;
extern uint sm_dir0, sm_dir1;
extern semaphore_t fd_sem;
extern int di_dma_chan;
extern uint8_t di_buffer[0x4000] __attribute__((aligned(8)));
extern uint32_t di_error_status;
extern uint8_t di_state;
void di_setup_hardware(void);
void di_dma_irq(void);
void dma_irq0(void);
void di_gpio_irq_cb(uint gpio, uint32_t events);
void di_ack_error(void);
int di_perform_command(uint32_t a, uint32_t b, uint32_t c);
void io_init_bus_pins(void);

// Local flash and the currently selected pair of disc handles.
extern FIL di_file;
extern DIR di_dir;
extern int di_fs, active_fs;
extern uint8_t fs_result, dir_open;
extern uint8_t link_stream_active, cache_disabled;
extern uint64_t di_file_size;
extern uint8_t fid_bitmap[32];
void di_stream_file(uint32_t len);
int __not_in_flash_func(di_stream_net)(uint32_t addr, uint32_t len, uint sm, uint32_t fd);

// Configuration from /config.ini, shared by the parser and the IPC handler.
extern int res_ini;
extern struct ipc_cfg_t msg_cfg;
extern uint8_t ipc_cfg_dirty;
int config_ini_handler(void *user, const char *section, const char *name, const char *value);

static inline void di_sm_stop(void)
{
    pio_sm_set_enabled(pio0, sm_di, false);
    gpio_put(DI_PIN_DSTRB, 1);
    gpio_set_dir(DI_PIN_DSTRB, GPIO_OUT);
    gpio_set_function(DI_PIN_DSTRB, GPIO_FUNC_SIO);
    pio_sm_drain_tx_fifo(pio0, sm_di);
    pio_sm_clear_fifos(pio0, sm_di);
    pio_sm_restart(pio0, sm_di);
}

static inline void di_sm_start(void)
{
    pio_sm_exec_wait_blocking(pio0, sm_di, pio_encode_set(pio_x, 8) | pio_encode_sideset(1, 1));
    pio_sm_exec_wait_blocking(pio0, sm_di, pio_encode_set(pio_y, 2) | pio_encode_sideset(1, 1));
    pio_sm_exec_wait_blocking(pio0, sm_di, pio_encode_jmp(sm_di_offset) | pio_encode_sideset(1, 1));
    gpio_set_function(DI_PIN_DSTRB, GPIO_FUNC_PIO0);
    pio_sm_set_enabled(pio0, sm_di, true);
}
