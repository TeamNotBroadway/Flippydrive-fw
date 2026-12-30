#include "pico/flash.h"
#include "hardware/dma.h"
#include "hardware/irq.h"
#include "hardware/structs/busctrl.h"
#include "hardware/watchdog.h"
#include "audio.h"
#include "di_internal.h"
#include "ioexp.h"
#include "log.h"
#include "ai.pio.h"

uint8_t di_buffer[0x4000] __attribute__((aligned(8)));
uint8_t fs_result, dir_open;
uint sm_ai_offset;
DIR di_dir;

// Receive len bytes from the host into di_buffer + offset (DMA from the DI state machine
// RX FIFO, byte-swapped); the DMA IRQ handler releases fd_sem.
void di_blocking_recv(uint32_t len, uint32_t offset)
{
    di_sm_stop();
    sem_init(&fd_sem, 0, 1);

    di_dma_chan = dma_claim_unused_channel(true);
    dma_channel_config c = dma_channel_get_default_config(di_dma_chan);
    channel_config_set_transfer_data_size(&c, DMA_SIZE_32);
    channel_config_set_read_increment(&c, false);
    channel_config_set_write_increment(&c, true);
    channel_config_set_dreq(&c, pio_get_dreq(pio0, sm_di, false));
    channel_config_set_bswap(&c, true);
    channel_config_set_high_priority(&c, true);
    dma_channel_configure(di_dma_chan, &c, di_buffer + offset, &pio0->rxf[sm_di], len >> 2, false);
    dma_channel_set_irq0_enabled(di_dma_chan, true);
    irq_set_enabled(DMA_IRQ_0, true);
    dma_channel_start(di_dma_chan);

    pio_sm_put_blocking(pio0, sm_di, len - 4);
    pio_sm_exec_wait_blocking(pio0, sm_di, pio_encode_pull(false, true) | pio_encode_sideset(1, 1));
    pio_sm_exec_wait_blocking(pio0, sm_di, pio_encode_mov(pio_x, pio_osr) | pio_encode_sideset(1, 1));
    pio_sm_exec_wait_blocking(pio0, sm_di, pio_encode_set(pio_y, 2) | pio_encode_sideset(1, 1));
    pio_sm_exec_wait_blocking(pio0, sm_di, pio_encode_jmp(sm_di_offset) | pio_encode_sideset(1, 1));
    gpio_set_function(DI_PIN_DSTRB, GPIO_FUNC_PIO0);
    pio_sm_set_enabled(pio0, sm_di, true);

    sem_acquire_blocking(&fd_sem);

    di_sm_stop();
    sem_init(&fd_sem, 0, 1);
    di_sm_start();
}

void __not_in_flash_func(di_worker)(void)
{
    flash_safe_execute_core_init();
    LOG("DI", "Starting up PIO DI\n");
    sem_init(&fd_sem, 0, 1);
    irq_set_exclusive_handler(DMA_IRQ_0, dma_irq0);
    irq_set_enabled(DMA_IRQ_0, true);
    gpio_set_irq_callback(di_gpio_irq_cb);
    irq_set_enabled(IO_IRQ_BANK0, true);
    busctrl_hw->priority = BUSCTRL_BUS_PRIORITY_DMA_R_BITS | BUSCTRL_BUS_PRIORITY_DMA_W_BITS;
    sm_ai_offset = pio_add_program(pio1, &ai_program);
    sm_ai = pio_claim_unused_sm(pio1, true);
    LOG("DI", "ai_program offset %d\n", sm_ai_offset);
    di_setup_hardware();
    watchdog_hw->ctrl &= ~WATCHDOG_CTRL_ENABLE_BITS;
    io_expander_put(6, false);
    LOG("DI", "Ready\n");
    fs_result = f_opendir(&di_dir, "/");
    if (fs_result != 0)
        LOG("DI", "Unable to open root directory\n");
    else
        dir_open = 1;
    for (;;) {
        uint32_t a = pio_sm_get_blocking(pio0, sm_di);
        uint32_t b, c;
        while (pio_sm_is_rx_fifo_empty(pio0, sm_di))
            tight_loop_contents();
        b = pio0->rxf[sm_di];
        while (pio_sm_is_rx_fifo_empty(pio0, sm_di))
            tight_loop_contents();
        c = pio0->rxf[sm_di];
        gpio_set_irq_enabled(27, GPIO_IRQ_EDGE_FALL, true);
        if (di_perform_command(a, b, c)) {
            pio_sm_put_blocking(pio0, sm_di, 0);
            LOG("DI", "!!!UNHANDLED CMD %02X!!!\n", a >> 24);
        }
    }
}
