// ESP QSPI interface on PIO1. Names are ours.
#include <stdio.h>
#include "pico/stdlib.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"
#include "hardware/pio.h"
#include "hardware/structs/busctrl.h"
#include "qspi.pio.h"
#include "bootloader.h"

uint sm_qspi_in;
uint sm_qspi_in_offset;
uint sm_qspi_out;
uint sm_qspi_out_offset;
uint sm_qspi_out_status;
uint sm_qspi_out_status_offset;
uint32_t qspi_dma_ch;
uint32_t read_remaining;

void qspi_init(void)
{
    busctrl_hw->priority = BUSCTRL_BUS_PRIORITY_DMA_W_BITS | BUSCTRL_BUS_PRIORITY_DMA_R_BITS;

    sm_qspi_out_offset = pio_add_program(pio1, &qspi_out_program);
    sm_qspi_out_status_offset = pio_add_program(pio1, &qspi_out_status_program);
    sm_qspi_in_offset = pio_add_program(pio1, &qspi_in_program);
    sm_qspi_out = pio_claim_unused_sm(pio1, true);
    sm_qspi_out_status = pio_claim_unused_sm(pio1, true);
    sm_qspi_in = pio_claim_unused_sm(pio1, true);

    printf("qspi_in_program offset %d\n", sm_qspi_in_offset);
    printf("qspi_out_program offset %d\n", sm_qspi_out_offset);
    printf("qspi_out_status_program offset %d\n", sm_qspi_out_status_offset);

    qspi_out_program_init(pio1, sm_qspi_out, sm_qspi_out_offset, 12);
    qspi_out_status_program_init(pio1, sm_qspi_out_status, sm_qspi_out_status_offset);
    qspi_in_program_init(pio1, sm_qspi_in, sm_qspi_in_offset, 12);
}

// Stop, flush and restart the three QSPI state machines at their program starts.
void __not_in_flash_func(qspi_reset_sms)(void)
{
    pio_sm_set_enabled(pio1, sm_qspi_out, false);
    pio_sm_set_enabled(pio1, sm_qspi_out_status, false);
    pio_sm_set_enabled(pio1, sm_qspi_in, false);
    pio_sm_clear_fifos(pio1, sm_qspi_out);
    pio_sm_clear_fifos(pio1, sm_qspi_out_status);
    pio_sm_clear_fifos(pio1, sm_qspi_in);
    pio_sm_restart(pio1, sm_qspi_out);
    pio_sm_restart(pio1, sm_qspi_out_status);
    pio_sm_restart(pio1, sm_qspi_in);
    pio_sm_exec_wait_blocking(pio1, sm_qspi_out, pio_encode_jmp(sm_qspi_out_offset));
    pio_sm_exec_wait_blocking(pio1, sm_qspi_out_status, pio_encode_jmp(sm_qspi_out_status_offset));
    pio_sm_exec_wait_blocking(pio1, sm_qspi_in, pio_encode_jmp(sm_qspi_in_offset));
}

// Receive len bytes (clamped to 0x4000) from the ESP over PIO1 RX into dst.
void __not_in_flash_func(esp_dma_read)(void *dst, uint32_t len, uint32_t *done, int async)
{
    int ch = dma_claim_unused_channel(true);
    qspi_dma_ch = ch;
    dma_channel_config c = dma_channel_get_default_config(ch);
    channel_config_set_read_increment(&c, false);
    channel_config_set_write_increment(&c, true);
    channel_config_set_dreq(&c, pio_get_dreq(pio1, sm_qspi_in, false));
    channel_config_set_bswap(&c, true);
    channel_config_set_high_priority(&c, true);
    if (len > 0x4000)
        len = 0x4000;
    *done = len;
    dma_channel_configure(qspi_dma_ch, &c, dst, &pio1->rxf[sm_qspi_in], len >> 2, true);
    gpio_put(20, 0);
    while (gpio_get(17))
        ;
    gpio_put(20, 1);
    read_remaining -= len;
    if (!async) {
        dma_channel_wait_for_finish_blocking(qspi_dma_ch);
        dma_channel_cleanup(qspi_dma_ch);
        dma_channel_unclaim(qspi_dma_ch);
        return;
    }
}

// Send len bytes to the ESP over PIO1 TX. Returns 1 on timeout. If cont is nonzero the receive
// side is left armed for cont bytes, otherwise the state machines are reset.
int __not_in_flash_func(qspi_send)(const void *src, uint32_t len, uint32_t cont)
{
    pio_sm_set_enabled(pio1, sm_qspi_in, false);
    pio_sm_set_consecutive_pindirs(pio1, sm_qspi_out, 12, 4, true);
    pio_sm_put_blocking(pio1, sm_qspi_out_status, len * 2 - 1);
    pio_sm_exec_wait_blocking(pio1, sm_qspi_out_status, pio_encode_pull(false, true));
    pio_sm_exec_wait_blocking(pio1, sm_qspi_out_status, pio_encode_mov(pio_x, pio_osr));
    pio_set_sm_mask_enabled(pio1, 1u << sm_qspi_out, true);
    pio_set_sm_mask_enabled(pio1, 1u << sm_qspi_out_status, true);
    int ch = dma_claim_unused_channel(true);
    dma_channel_config c = dma_channel_get_default_config(ch);
    channel_config_set_write_increment(&c, false);
    channel_config_set_dreq(&c, pio_get_dreq(pio1, sm_qspi_out, true));
    channel_config_set_bswap(&c, true);
    channel_config_set_high_priority(&c, true);
    dma_channel_configure(ch, &c, &pio1->txf[sm_qspi_out], src, len >> 2, true);
    gpio_put(20, 0);
    while (gpio_get(17))
        ;
    gpio_put(20, 1);
    absolute_time_t t0 = get_absolute_time();
    while (pio_sm_is_rx_fifo_empty(pio1, sm_qspi_out_status)) {
        if (absolute_time_diff_us(t0, get_absolute_time()) > 0x3d0ce7)
            goto timeout;
    }
    (void)pio_sm_get_blocking(pio1, sm_qspi_out_status);
    dma_channel_cleanup(ch);
    dma_channel_unclaim(ch);
    read_remaining = cont;
    if (cont != 0) {
        pio_sm_set_enabled(pio1, sm_qspi_out, false);
        pio_sm_set_enabled(pio1, sm_qspi_out_status, false);
        pio_sm_set_consecutive_pindirs(pio1, sm_qspi_in, 12, 4, false);
        pio_sm_set_enabled(pio1, sm_qspi_in, true);
    } else {
        qspi_reset_sms();
    }
    return 0;
timeout:
    puts("QSPI timeout!");
    dma_channel_cleanup(ch);
    dma_channel_unclaim(ch);
    qspi_reset_sms();
    return 1;
}
