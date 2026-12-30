#include "pico/stdlib.h"
#include "hardware/pio.h"
#include "hardware/structs/busctrl.h"
#include "log.h"
#include "qspi.pio.h"
#include "pico/critical_section.h"
#include "main_ode.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"

#include "hardware/uart.h"
#include "hardware/timer.h"
// The QSPI link's PIO1 state machines. Names other than the programs' are ours.

#define QSPI_PIN_D0 12

uint sm_qspi_out_offset;
uint sm_qspi_out_status_offset;
uint sm_qspi_in_offset;
uint sm_qspi_out;
uint sm_qspi_out_status;
uint sm_qspi_in;

extern uint32_t qspi_dma_ch;
extern volatile uint32_t read_remaining;
extern bool esp_booted;

void qspi_init(void)
{
    busctrl_hw->priority = BUSCTRL_BUS_PRIORITY_DMA_W_BITS | BUSCTRL_BUS_PRIORITY_DMA_R_BITS;

    sm_qspi_out_offset = pio_add_program(pio1, &qspi_out_program);
    sm_qspi_out_status_offset = pio_add_program(pio1, &qspi_out_status_program);
    sm_qspi_in_offset = pio_add_program(pio1, &qspi_in_program);
    sm_qspi_out = pio_claim_unused_sm(pio1, true);
    sm_qspi_out_status = pio_claim_unused_sm(pio1, true);
    sm_qspi_in = pio_claim_unused_sm(pio1, true);

    LOG("QSPI", "qspi_in_program offset %d\n", sm_qspi_in_offset);
    LOG("QSPI", "qspi_out_program offset %d\n", sm_qspi_out_offset);
    LOG("QSPI", "qspi_out_status_program offset %d\n", sm_qspi_out_status_offset);

    {
        uint sm = sm_qspi_out;
        uint off = sm_qspi_out_offset;
        pio_sm_config c = qspi_out_program_get_default_config(off);
        sm_config_set_out_pins(&c, QSPI_PIN_D0, 4);
        pio_gpio_init(pio1, QSPI_PIN_D0);
        pio_gpio_init(pio1, QSPI_PIN_D0 + 1);
        pio_gpio_init(pio1, QSPI_PIN_D0 + 2);
        pio_gpio_init(pio1, QSPI_PIN_D0 + 3);
        sm_config_set_out_shift(&c, false, true, 32);
        sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_TX);
        pio_sm_init(pio1, sm, off, &c);
    }
    {
        uint sm = sm_qspi_out_status;
        uint off = sm_qspi_out_status_offset;
        pio_sm_config c = qspi_out_status_program_get_default_config(off);
        pio_sm_init(pio1, sm, off, &c);
    }
    {
        uint sm = sm_qspi_in;
        uint off = sm_qspi_in_offset;
        pio_sm_config c = qspi_in_program_get_default_config(off);
        sm_config_set_in_pins(&c, QSPI_PIN_D0);
        sm_config_set_in_shift(&c, false, true, 32);
        sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_RX);
        pio_sm_init(pio1, sm, off, &c);
    }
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

// Discard whatever the ESP still has queued for the current transfer.
void __not_in_flash_func(qspi_abort_rx)(void)
{
    if (read_remaining == 0)
        return;
    int ch = dma_claim_unused_channel(true);
    qspi_dma_ch = ch;
    dma_channel_config c = dma_channel_get_default_config(ch);
    channel_config_set_read_increment(&c, false);
    channel_config_set_write_increment(&c, false);
    channel_config_set_dreq(&c, pio_get_dreq(pio1, sm_qspi_in, false));
    channel_config_set_bswap(&c, true);
    channel_config_set_high_priority(&c, true);
    uint32_t sink;
    LOG("QSPI", "Aborting %d\n", read_remaining);
    while (read_remaining != 0) {
        uint32_t n = read_remaining < 0x4000 ? read_remaining : 0x4000;
        LOG("QSPI", "Abort read %x %x\n", read_remaining, n);
        dma_channel_configure(qspi_dma_ch, &c, &sink, &pio1->rxf[sm_qspi_in], n >> 2, true);
        gpio_put(20, 0);
        while (gpio_get(17))
            ;
        gpio_put(20, 1);
        read_remaining -= n;
        dma_channel_wait_for_finish_blocking(qspi_dma_ch);
    }
    dma_channel_cleanup(qspi_dma_ch);
    dma_channel_unclaim(qspi_dma_ch);
}

void __not_in_flash_func(esp_dma_wait)(void)
{
    dma_channel_wait_for_finish_blocking(qspi_dma_ch);
    dma_channel_cleanup(qspi_dma_ch);
    dma_channel_unclaim(qspi_dma_ch);
}

// Receive len bytes (clamped to 0x4000) from the ESP over PIO1 RX into dst.
void __not_in_flash_func(qspi_rx_data)(void *dst, uint32_t len, uint32_t *done, int async)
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
    if (!async)
        esp_dma_wait();
}

// Send len bytes to the ESP over PIO1 TX. Returns 1 on timeout. If cont is nonzero the receive
// side is left armed for cont bytes, otherwise the state machines are reset.
int __not_in_flash_func(qspi_tx_data)(const void *src, uint32_t len, uint32_t cont)
{
    uint32_t len_plus_3 = len + 3;
    pio_sm_set_enabled(pio1, sm_qspi_in, false);
    pio_sm_set_consecutive_pindirs(pio1, sm_qspi_out, 12, 4, true);
    uint ssm = sm_qspi_out_status;
    // Two nibbles per byte, rounded up to a whole DMA word. JMP X-- counts through zero.
    uint32_t xfer = (len_plus_3 & ~3u) * 2 - 1;
    pio_sm_put_blocking(pio1, ssm, xfer);
    pio_sm_exec_wait_blocking(pio1, ssm, pio_encode_pull(false, true));
    pio_sm_exec_wait_blocking(pio1, ssm, pio_encode_mov(pio_x, pio_osr));
    pio_set_sm_mask_enabled(pio1, 1u << sm_qspi_out, true);
    pio_set_sm_mask_enabled(pio1, 1u << ssm, true);
    int ch = dma_claim_unused_channel(true);
    dma_channel_config c = dma_channel_get_default_config(ch);
    channel_config_set_write_increment(&c, false);
    channel_config_set_dreq(&c, pio_get_dreq(pio1, sm_qspi_out, true));
    channel_config_set_bswap(&c, true);
    channel_config_set_high_priority(&c, true);
    dma_channel_configure(ch, &c, &pio1->txf[sm_qspi_out], src, len_plus_3 >> 2, true);
    if (!esp_booted) {
        uart_init(uart0, 115200);
        gpio_set_function(13, GPIO_FUNC_UART);
        uart_set_hw_flow(uart0, false, false);
        uart_set_format(uart0, 8, 1, UART_PARITY_NONE);
        uart_set_fifo_enabled(uart0, false);
        puts("Waiting for ESP to boot");
        do {
            while (!uart_is_readable(uart0))
                ;
        } while (uart_getc(uart0) != 'e');
        puts("ESP is ready");
        gpio_set_function(13, GPIO_FUNC_PIO1);
        esp_booted = true;
    }
    gpio_put(20, 0);
    while (gpio_get(17))
        ;
    gpio_put(20, 1);
    absolute_time_t t0 = get_absolute_time();
    while (pio_sm_is_rx_fifo_empty(pio1, sm_qspi_out_status)) {
        if (absolute_time_diff_us(t0, get_absolute_time()) > 0x3d0ce7) {
            puts("QSPI timeout!");
            dma_channel_cleanup(ch);
            dma_channel_unclaim(ch);
            qspi_reset_sms();
            return 1;
        }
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
}
