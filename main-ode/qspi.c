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

uint qspi_out_offset;
uint qspi_out_status_offset;
uint qspi_in_offset;
uint qspi_out_sm;
uint qspi_out_status_sm;
uint qspi_in_sm;
// RAM-resident functions of main-ode, second range: audio buffer state, ESP DMA transfers. Names are ours.

extern volatile uint8_t aud_buf_state[9];
extern critical_section_t aud_cs;

extern mutex_t link_mutex, flash_mutex;
extern struct esp_rx_buf esp_rx;
extern uint qspi_out_sm, qspi_out_status_sm, qspi_in_sm;
extern uint qspi_out_offset, qspi_out_status_offset, qspi_in_offset;
extern uint32_t esp_dma_ch;
extern volatile uint32_t esp_remaining;
extern bool esp_booted;

void qspi_init(void);
void __not_in_flash_func(esp_dma_wait)(void);

void qspi_init(void)
{
    busctrl_hw->priority = BUSCTRL_BUS_PRIORITY_DMA_W_BITS | BUSCTRL_BUS_PRIORITY_DMA_R_BITS;

    qspi_out_offset = pio_add_program(pio1, &qspi_out_program);
    qspi_out_status_offset = pio_add_program(pio1, &qspi_out_status_program);
    qspi_in_offset = pio_add_program(pio1, &qspi_in_program);
    qspi_out_sm = pio_claim_unused_sm(pio1, true);
    qspi_out_status_sm = pio_claim_unused_sm(pio1, true);
    qspi_in_sm = pio_claim_unused_sm(pio1, true);

    LOG("QSPI", "qspi_in_program offset %d\n", qspi_in_offset);
    LOG("QSPI", "qspi_out_program offset %d\n", qspi_out_offset);
    LOG("QSPI", "qspi_out_status_program offset %d\n", qspi_out_status_offset);

    {
        uint sm = qspi_out_sm;
        uint off = qspi_out_offset;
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
        uint sm = qspi_out_status_sm;
        uint off = qspi_out_status_offset;
        pio_sm_config c = qspi_out_status_program_get_default_config(off);
        pio_sm_init(pio1, sm, off, &c);
    }
    {
        uint sm = qspi_in_sm;
        uint off = qspi_in_offset;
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
    pio_sm_set_enabled(pio1, qspi_out_sm, false);
    pio_sm_set_enabled(pio1, qspi_out_status_sm, false);
    pio_sm_set_enabled(pio1, qspi_in_sm, false);
    pio_sm_clear_fifos(pio1, qspi_out_sm);
    pio_sm_clear_fifos(pio1, qspi_out_status_sm);
    pio_sm_clear_fifos(pio1, qspi_in_sm);
    pio_sm_restart(pio1, qspi_out_sm);
    pio_sm_restart(pio1, qspi_out_status_sm);
    pio_sm_restart(pio1, qspi_in_sm);
    pio_sm_exec_wait_blocking(pio1, qspi_out_sm, pio_encode_jmp(qspi_out_offset));
    pio_sm_exec_wait_blocking(pio1, qspi_out_status_sm, pio_encode_jmp(qspi_out_status_offset));
    pio_sm_exec_wait_blocking(pio1, qspi_in_sm, pio_encode_jmp(qspi_in_offset));
}

// Discard whatever the ESP still has queued for the current transfer.
void __not_in_flash_func(esp_drain)(void)
{
    if (esp_remaining == 0)
        return;
    int ch = dma_claim_unused_channel(true);
    esp_dma_ch = ch;
    dma_channel_config c = dma_channel_get_default_config(ch);
    channel_config_set_read_increment(&c, false);
    channel_config_set_write_increment(&c, false);
    channel_config_set_dreq(&c, pio_get_dreq(pio1, qspi_in_sm, false));
    channel_config_set_bswap(&c, true);
    channel_config_set_high_priority(&c, true);
    uint32_t sink;
    LOG("QSPI", "Aborting %d\n", esp_remaining);
    while (esp_remaining != 0) {
        uint32_t n = esp_remaining < 0x4000 ? esp_remaining : 0x4000;
        LOG("QSPI", "Abort read %x %x\n", esp_remaining, n);
        dma_channel_configure(esp_dma_ch, &c, &sink, &pio1->rxf[qspi_in_sm], n >> 2, true);
        gpio_put(20, 0);
        while (gpio_get(17))
            ;
        gpio_put(20, 1);
        esp_remaining -= n;
        dma_channel_wait_for_finish_blocking(esp_dma_ch);
    }
    dma_channel_cleanup(esp_dma_ch);
    dma_channel_unclaim(esp_dma_ch);
}

void __not_in_flash_func(esp_dma_wait)(void)
{
    dma_channel_wait_for_finish_blocking(esp_dma_ch);
    dma_channel_cleanup(esp_dma_ch);
    dma_channel_unclaim(esp_dma_ch);
}

// Receive len bytes (clamped to 0x4000) from the ESP over PIO1 RX into dst.
void __not_in_flash_func(esp_dma_read)(void *dst, uint32_t len, uint32_t *done, int async)
{
    int ch = dma_claim_unused_channel(true);
    esp_dma_ch = ch;
    dma_channel_config c = dma_channel_get_default_config(ch);
    channel_config_set_read_increment(&c, false);
    channel_config_set_write_increment(&c, true);
    channel_config_set_dreq(&c, pio_get_dreq(pio1, qspi_in_sm, false));
    channel_config_set_bswap(&c, true);
    channel_config_set_high_priority(&c, true);
    if (len > 0x4000)
        len = 0x4000;
    *done = len;
    dma_channel_configure(esp_dma_ch, &c, dst, &pio1->rxf[qspi_in_sm], len >> 2, true);
    gpio_put(20, 0);
    while (gpio_get(17))
        ;
    gpio_put(20, 1);
    esp_remaining -= len;
    if (!async)
        esp_dma_wait();
}

// Send len bytes to the ESP over PIO1 TX. Returns 1 on timeout. If cont is nonzero the receive
// side is left armed for cont bytes, otherwise the state machines are reset.
int __not_in_flash_func(qspi_send)(const void *src, uint32_t len, uint32_t cont)
{
    uint32_t words = len + 3;
    pio_sm_set_enabled(pio1, qspi_in_sm, false);
    pio_sm_set_consecutive_pindirs(pio1, qspi_out_sm, 12, 4, true);
    uint ssm = qspi_out_status_sm;
    uint32_t xfer = (words & ~3u) * 2 - 1;
    while (pio_sm_is_tx_fifo_full(pio1, ssm))
        ;
    pio_sm_put(pio1, ssm, xfer);
    pio_sm_exec_wait_blocking(pio1, ssm, 0x80a0);
    pio_sm_exec_wait_blocking(pio1, ssm, 0xa027);
    pio_set_sm_mask_enabled(pio1, 1u << qspi_out_sm, true);
    pio_set_sm_mask_enabled(pio1, 1u << ssm, true);
    int ch = dma_claim_unused_channel(true);
    dma_channel_config c = dma_channel_get_default_config(ch);
    channel_config_set_write_increment(&c, false);
    channel_config_set_dreq(&c, pio_get_dreq(pio1, qspi_out_sm, true));
    channel_config_set_bswap(&c, true);
    channel_config_set_high_priority(&c, true);
    dma_channel_configure(ch, &c, &pio1->txf[qspi_out_sm], src, words >> 2, true);
    if ((!esp_booted)) {
        uart_init(uart0, 115200);
        gpio_set_function(13, GPIO_FUNC_UART);
        uart_set_hw_flow(uart0, false, false);
        uart_set_format(uart0, 8, 1, UART_PARITY_NONE);
        uart_set_fifo_enabled(uart0, false);
        puts("Waiting for ESP to boot");
        do {
            while (!uart_is_readable(uart0))
                ;
            while (!uart_is_readable(uart0))
                ;
        } while ((uart0_hw->dr & 0xff) != 'e');
        puts("ESP is ready");
        gpio_set_function(13, GPIO_FUNC_PIO1);
        esp_booted = true;
    }
    gpio_put(20, 0);
    while (gpio_get(17))
        ;
    gpio_put(20, 1);
    uint64_t t0 = time_us_64();
    while (pio_sm_is_rx_fifo_empty(pio1, qspi_out_status_sm)) {
        if (((int64_t)(time_us_64() - t0) > 0x3d0ce7)) {
            puts("QSPI timeout!");
            dma_channel_cleanup(ch);
            dma_channel_unclaim(ch);
            qspi_reset_sms();
            return 1;
        }
    }
    (void)pio_sm_get_blocking(pio1, qspi_out_status_sm);
    dma_channel_cleanup(ch);
    dma_channel_unclaim(ch);
    esp_remaining = cont;
    if (__builtin_expect(cont == 0, 0)) {
        qspi_reset_sms();
    } else {
        pio_sm_set_enabled(pio1, qspi_out_sm, false);
        pio_sm_set_enabled(pio1, qspi_out_status_sm, false);
        pio_sm_set_consecutive_pindirs(pio1, qspi_in_sm, 12, 4, false);
        pio_sm_set_enabled(pio1, qspi_in_sm, true);
    }
    return 0;
}
