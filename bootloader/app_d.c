// Bootloader DI command handlers, DI GPIO IRQ, core 1 entry. Names are ours.
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "pico/flash.h"
#include "hardware/pio.h"
#include "hardware/gpio.h"
#include "hardware/irq.h"
#include "hardware/structs/busctrl.h"
#include "bootloader.h"
#include "di.h"
#include "di.pio.h"

#define DI_PIN_DSTRB 28
#define DI_PIN_DIR 27
#define DI_PIN_BRK 21
#define DI_PIN_RESET 26

uint sm_di;
uint sm_di_offset;
extern const struct pio_program boot_di_program;
extern const struct pio_program boot_di_dir_program;
extern const uint8_t gc_disc[];
extern const uint32_t gc_disc_size;
volatile uint8_t boot_update_request;
volatile uint8_t boot_request;
volatile uint8_t boot_esp_ready;
volatile uint8_t force_update;
volatile uint8_t restore_factory;
uint32_t bus_pin_table;

int __not_in_flash_func(cmd_fd_status)(uint32_t a, uint32_t b, uint32_t c)
{
    const uint32_t *p = (const uint32_t *)&fd_status;
    for (int i = 0; i < (int)(sizeof fd_status / 4); i++)
        pio_sm_put_blocking(pio0, sm_di, p[i]);
    return 0;
}

int __not_in_flash_func(cmd_request_error)(uint32_t a, uint32_t b, uint32_t c)
{
    pio_sm_put_blocking(pio0, sm_di, 0);
    cdc_printf("DI ERROR_STATUS\n");
    return 0;
}

int __not_in_flash_func(cmd_motor_stop)(uint32_t a, uint32_t b, uint32_t c)
{
    pio_sm_put_blocking(pio0, sm_di, 0);
    cdc_printf("DI MOTOR_STOP\n");
    return 0;
}

int __not_in_flash_func(cmd_read)(uint32_t a, uint32_t offset, uint32_t len)
{
    uint32_t pos = offset << 2;
    len &= ~31u;
    cdc_printf("DI READ 0x%08X len 0x%X\n", pos, len);
    for (uint32_t i = 0; i < len; i += 4) {
        uint32_t w = 0;
        if (pos + i < gc_disc_size)
            w = *(const uint32_t *)(gc_disc + pos + i);
        pio_sm_put_blocking(pio0, sm_di, w);
        if (!gpio_get(DI_PIN_RESET))
            break;
    }
    return 0;
}

int __not_in_flash_func(cmd_dol_list)(uint32_t a, uint32_t b, uint32_t c)
{
    const uint32_t *p = (const uint32_t *)&dol_list;
    for (unsigned i = 0; i < sizeof dol_list / sizeof *p; i++)
        pio_sm_put_blocking(pio0, sm_di, p[i]);
    for (int i = 0; i < 8; i++)
        cdc_printf("DI FIRMWARE_DOL_LIST %s\n", dol_list.name[i]);
    cdc_printf("DI FIRMWARE_DOL_LIST COMPLETE\n");
    return 0;
}

int __not_in_flash_func(cmd_seek)(uint32_t a, uint32_t offset, uint32_t len)
{
    cdc_printf("DI SEEK 0x%08X\n", offset << 2);
    pio_sm_put_blocking(pio0, sm_di, 0);
    (void)sio_hw->gpio_in;
    return 0;
}

// The magic values in c select which flag is raised; the reply is the fixed inquiry block.
int __not_in_flash_func(cmd_inquire)(uint32_t a, uint32_t b, uint32_t c)
{
    if (b == INQUIRY_BOOT_MAGIC) {
        switch (c) {
        case INQUIRY_UPDATE:
            boot_update_request = 1;
            break;
        case INQUIRY_BOOT:
            expander_set(6, true);
            boot_request = 1;
            break;
        case INQUIRY_ESP_READY:
            expander_set(6, true);
            boot_esp_ready = 1;
            break;
        }
    }
    pio_sm_put_blocking(pio0, sm_di, 1);
    pio_sm_put_blocking(pio0, sm_di, 0x20042220);
    pio_sm_put_blocking(pio0, sm_di, __builtin_bswap32((restore_factory ? 0x06000002 : 0x06000000) | force_update));
    pio_sm_put_blocking(pio0, sm_di, 0x0c000401);
    for (int i = 0; i < 4; i++)
        pio_sm_put_blocking(pio0, sm_di, 0);
    cdc_printf("DI INQUIRE 0x%08X 0x%08X\n", b, c);
    return 0;
}

int __not_in_flash_func(cmd_audio_config)(uint32_t a, uint32_t b, uint32_t c)
{
    sleep_ms(1);
    pio_sm_put_blocking(pio0, sm_di, 0);
    cdc_printf("DI STUB AUDIO_BUF_CONFIG 0x%08X\n", a);
    return 0;
}

static inline void di_sm_stop_inline(void)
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

// DIR falling: restart the state machine. BRK rising: reset the bus. RESET level: restart.
void __not_in_flash_func(di_gpio_irq)(uint gpio, uint32_t events)
{
    if (gpio == DI_PIN_DIR && (events & GPIO_IRQ_EDGE_FALL)) {
        di_sm_stop_inline();
        di_sm_start();
        gpio_set_irq_enabled(DI_PIN_DIR, GPIO_IRQ_EDGE_FALL, false);
    }
    if (gpio == DI_PIN_BRK && (events & GPIO_IRQ_EDGE_RISE)) {
        di_sm_stop_inline();
        gpio_put(DI_PIN_BRK, 0);
        gpio_set_dir(DI_PIN_BRK, GPIO_OUT);
        cdc_printf("DI BRK received\n");
        busy_wait_ms(50);
        gpio_set_dir(DI_PIN_BRK, GPIO_IN);
        di_sm_start();
    }
    if (gpio == DI_PIN_RESET) {
        if (events & GPIO_IRQ_LEVEL_LOW) {
            gpio_set_irq_enabled(DI_PIN_RESET, GPIO_IRQ_LEVEL_LOW, false);
            di_sm_stop_inline();
            di_sm_start();
            cdc_printf("DI Reset drive\n");
            gpio_set_irq_enabled(DI_PIN_RESET, GPIO_IRQ_LEVEL_HIGH, true);
        } else if (events & GPIO_IRQ_LEVEL_HIGH) {
            gpio_set_irq_enabled(DI_PIN_RESET, GPIO_IRQ_LEVEL_HIGH, false);
            gpio_set_irq_enabled(DI_PIN_RESET, GPIO_IRQ_LEVEL_LOW, true);
        }
    }
    gpio_acknowledge_irq(gpio, events);
}

__attribute__((noinline)) void __not_in_flash_func(di_sm_stop)(void)
{
    di_sm_stop_inline();
}

// Hand the bus to the pass-through pin setup; does not return.
int __not_in_flash_func(bypass_enter)(uint32_t a, uint32_t b, uint32_t c)
{
    pio_sm_put_blocking(pio0, sm_di, 0);
    cdc_printf("DI Entering Bypass\n");
    gpio_set_irq_enabled(DI_PIN_BRK, GPIO_IRQ_EDGE_RISE, false);
    gpio_set_irq_enabled(DI_PIN_RESET, GPIO_IRQ_LEVEL_LOW | GPIO_IRQ_LEVEL_HIGH, false);
    gpio_set_irq_enabled(DI_PIN_DIR, GPIO_IRQ_EDGE_FALL, false);
    irq_set_enabled(IO_IRQ_BANK0, false);
    di_sm_stop();
    bypass_pins_init();
    for (;;)
        ;
}

static inline void di_program_init(PIO pio, uint sm, uint offset)
{
    pio_sm_config c = di_program_get_default_config(offset);
    sm_config_set_out_pins(&c, 0, 8);
    sm_config_set_set_pins(&c, 0, 0);
    pio_sm_set_consecutive_pindirs(pio, sm, DI_PIN_DSTRB, 1, true);
    sm_config_set_sideset_pins(&c, DI_PIN_DSTRB);
    sm_config_set_jmp_pin(&c, 25);
    sm_config_set_in_shift(&c, false, true, 32);
    sm_config_set_out_shift(&c, true, true, 32);
    pio_sm_init(pio, sm, offset, &c);
    pio_sm_exec(pio, sm, pio_encode_set(pio_x, 8) | pio_encode_sideset(1, 1));
    pio_sm_exec(pio, sm, pio_encode_set(pio_y, 2) | pio_encode_sideset(1, 1));
    gpio_set_function(DI_PIN_DSTRB, GPIO_FUNC_PIO0);
    pio_sm_set_enabled(pio, sm, true);
}

void __not_in_flash_func(core1_entry)(void)
{
    flash_safe_execute_core_init();
    multicore_lockout_victim_init();
    cdc_printf("DI Starting up PIO DI\n");
    bus_pin_table = 0x00010203;
    gpio_set_irq_callback(di_gpio_irq);
    irq_set_enabled(IO_IRQ_BANK0, true);
    busctrl_hw->priority = BUSCTRL_BUS_PRIORITY_DMA_R_BITS | BUSCTRL_BUS_PRIORITY_DMA_W_BITS;
    uint dir_off = pio_add_program(pio0, &boot_di_dir_program);
    uint dir_sm_lo = pio_claim_unused_sm(pio0, true);
    uint dir_sm_hi = pio_claim_unused_sm(pio0, true);
    sm_di_offset = pio_add_program(pio0, &boot_di_program);
    sm_di = pio_claim_unused_sm(pio0, true);
    cdc_printf("DI dir_ctl_program 1 offset %d\n", dir_off);
    cdc_printf("DI dir_ctl_program 2 offset %d\n", dir_off);
    cdc_printf("DI di_program offset %d\n", sm_di_offset);
    di_dir_sm_init(dir_sm_lo, dir_off, 0);
    di_dir_sm_init(dir_sm_hi, dir_off, 4);
    di_program_init(pio0, sm_di, sm_di_offset);
    gpio_set_irq_enabled(DI_PIN_BRK, GPIO_IRQ_EDGE_RISE, true);
    gpio_set_irq_enabled(DI_PIN_RESET, GPIO_IRQ_LEVEL_LOW | GPIO_IRQ_LEVEL_HIGH, true);
    for (;;) {
        while (pio_sm_is_rx_fifo_empty(pio0, sm_di))
            ;
        uint32_t a = pio0->rxf[sm_di];
        while (pio_sm_is_rx_fifo_empty(pio0, sm_di))
            ;
        uint32_t b = pio0->rxf[sm_di];
        while (pio_sm_is_rx_fifo_empty(pio0, sm_di))
            ;
        uint32_t d = pio0->rxf[sm_di];
        gpio_set_irq_enabled(DI_PIN_DIR, GPIO_IRQ_EDGE_FALL, true);
        if (di_dispatch(a, b, d)) {
            pio_sm_put_blocking(pio0, sm_di, 0);
            cdc_printf("DI !!!UNHANDLED CMD %02X!!!\n", a >> 24);
        }
    }
}
