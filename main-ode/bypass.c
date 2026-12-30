#include "hardware/dma.h"
#include "hardware/irq.h"
#include "audio.h"
#include "di_internal.h"
#include "ioexp.h"
#include "log.h"
#include "bypass.pio.h"

uint sm_di_offset;
int di_dma_chan = -1;
uint sm_dir0, sm_dir1;

void __not_in_flash_func(di_dma_irq)(void)
{
    dma_channel_cleanup(di_dma_chan);
    dma_channel_unclaim(di_dma_chan);
    di_dma_chan = -1;
    sem_release(&fd_sem);
}

// Bypass mode: wait for the exit command (0xDC, magic words), restarting the DI state
// machine whenever GPIO 26 is low.
void __not_in_flash_func(bypass_wait)(void)
{
    for (;;) {
        uint sm = sm_di;
        if (pio_sm_get_rx_fifo_level(pio0, sm) > 2) {
            uint32_t a = pio0->rxf[sm];
            uint32_t b = pio0->rxf[sm];
            uint32_t c = pio0->rxf[sm];
            if ((a >> 24) == DI_CMD_BYPASS && b == BYPASS_EXIT_B && c == BYPASS_EXIT_C) {
                LOG("DI", "Exiting Bypass\n");
                return;
            }
            LOG("DI", "CMD,%08X,%08X,%08X\n", a, b, c);
            sm = sm_di;
        }
        if (!gpio_get(26)) {
            pio_sm_set_enabled(pio0, sm, false);
            pio_sm_clear_fifos(pio0, sm);
            pio_sm_restart(pio0, sm);
            pio_sm_exec_wait_blocking(pio0, sm, pio_encode_jmp(sm_di_offset));
            pio_sm_set_enabled(pio0, sm, true);
        }
    }
}

// Tear down the DI state machines and run the bypass program until bypass_wait sees the exit
// command, then bring DI back up.
int __not_in_flash_func(bypass_enter)(uint32_t a, uint32_t b, uint32_t unused)
{
    pio_sm_put_blocking(pio0, sm_di, 0);
    LOG("DI", "Entering Bypass\n");
    io_reset_bus_pins();
    pio_sm_set_enabled(pio0, sm_di, false);
    pio_sm_drain_tx_fifo(pio0, sm_di);
    pio_sm_clear_fifos(pio0, sm_di);
    pio_sm_restart(pio0, sm_di);
    sem_init(&fd_sem, 0, 1);
    gpio_set_irq_enabled(DI_PIN_BRK, GPIO_IRQ_EDGE_RISE, false);
    gpio_set_irq_enabled(DI_PIN_RESET, GPIO_IRQ_LEVEL_LOW | GPIO_IRQ_LEVEL_HIGH, false);
    gpio_set_irq_enabled(DI_PIN_DIR, GPIO_IRQ_EDGE_FALL, false);
    irq_set_enabled(IO_IRQ_BANK0, false);
    pio_sm_set_enabled(pio0, sm_dir0, false);
    pio_sm_set_enabled(pio0, sm_dir1, false);
    audio_streaming_abort();
    audio_dma_shutdown();
    pio_clear_instruction_memory(pio0);
    pio_sm_unclaim(pio0, sm_di);
    pio_sm_unclaim(pio0, sm_dir0);
    pio_sm_unclaim(pio0, sm_dir1);
    sm_di_offset = pio_add_program(pio0, &bypass_program);
    uint sm = pio_claim_unused_sm(pio0, true);
    uint off = sm_di_offset;
    sm_di = sm;
    pio_sm_config c = bypass_program_get_default_config(off);
    sm_config_set_in_shift(&c, false, true, 32);
    sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_RX);
    pio_sm_init(pio0, sm, off, &c);
    pio_sm_set_enabled(pio0, sm, true);
    bypass_wait();
    pio_sm_set_enabled(pio0, sm_di, false);
    pio_clear_instruction_memory(pio0);
    pio_sm_unclaim(pio0, sm_di);
    io_init_bus_pins();
    di_setup_hardware();
    io_expander_put(6, false);
    return 0;
}
