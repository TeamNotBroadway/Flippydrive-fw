#include "audio.h"
#include "di_internal.h"
#include "ioexp.h"
#include "log.h"
#include "di.pio.h"

void di_setup_hardware(void)
{
    uint dir_offset = pio_add_program(pio0, &di_dir_program);
    sm_dir0 = pio_claim_unused_sm(pio0, true);
    sm_dir1 = pio_claim_unused_sm(pio0, true);
    sm_di_offset = pio_add_program(pio0, &di_program);
    sm_di = pio_claim_unused_sm(pio0, true);
    LOG("DMA", "Configuring Audio DMA\n");
    audio_init_buffer_status();
    audio_dma_init();

    uint sm = sm_dir0;
    pio_sm_config c = di_dir_program_get_default_config(dir_offset);
    pio_sm_set_consecutive_pindirs(pio0, sm, 0, 4, false);
    sm_config_set_sideset_pins(&c, 0);
    pio_sm_init(pio0, sm, dir_offset, &c);
    pio_sm_set_enabled(pio0, sm, true);

    sm = sm_dir1;
    c = di_dir_program_get_default_config(dir_offset);
    pio_sm_set_consecutive_pindirs(pio0, sm, 4, 4, false);
    sm_config_set_sideset_pins(&c, 4);
    pio_sm_init(pio0, sm, dir_offset, &c);
    pio_sm_set_enabled(pio0, sm, true);

    sm = sm_di;
    uint offset = sm_di_offset;
    c = di_program_get_default_config(offset);
    sm_config_set_out_pins(&c, 0, 8);
    pio_sm_set_consecutive_pindirs(pio0, sm, DI_PIN_DSTRB, 1, true);
    sm_config_set_sideset_pins(&c, DI_PIN_DSTRB);
    sm_config_set_jmp_pin(&c, 25);
    sm_config_set_in_shift(&c, false, true, 32);
    sm_config_set_out_shift(&c, true, true, 32);
    pio_sm_init(pio0, sm, offset, &c);
    pio_sm_exec(pio0, sm, pio_encode_set(pio_x, 8) | pio_encode_sideset(1, 1));
    pio_sm_exec(pio0, sm, pio_encode_set(pio_y, 2) | pio_encode_sideset(1, 1));
    gpio_set_function(DI_PIN_DSTRB, GPIO_FUNC_PIO0);
    pio_sm_set_enabled(pio0, sm, true);

    if (gpio_get(DI_PIN_BRK))
        di_gpio_irq_cb(DI_PIN_BRK, GPIO_IRQ_EDGE_RISE);
    gpio_set_irq_enabled(DI_PIN_BRK, GPIO_IRQ_EDGE_RISE, true);
    gpio_set_irq_enabled(DI_PIN_RESET, GPIO_IRQ_LEVEL_LOW | GPIO_IRQ_LEVEL_HIGH, true);
    irq_set_enabled(IO_IRQ_BANK0, true);
}

// Report an error to the host and restart the DI state machine.
void di_error(uint32_t status)
{
    di_error_status = status;
    LOG("DI", "ERROR in-band 0x%08X\n", status);
    gpio_set_irq_enabled(DI_PIN_DIR, GPIO_IRQ_EDGE_FALL, false);
    di_sm_stop();
    sem_init(&fd_sem, 0, 1);
    io_expander_put(2, false);
    gpio_set_irq_enabled(DI_PIN_DIR, GPIO_IRQ_EDGE_FALL, true);
    di_sm_start();
}

void __attribute__((constructor(FD_CTOR_PRIORITY))) di_init_handlers(void)
{
    set_cmd_handler(DI_CMD_REQUEST_ERROR, cmd_request_error);
}

REGISTER_CMD(DI_CMD_STOP_MOTOR, cmd_motor_stop);

REGISTER_CMD(DI_CMD_INQUIRY, cmd_inquire);

REGISTER_CMD(DI_CMD_SEEK, cmd_seek);

REGISTER_CMD(DI_CMD_READ, cmd_read);

REGISTER_CMD(DI_CMD_WKF, cmd_wkf);

REGISTER_CMD(DI_CMD_BYPASS, bypass_enter);

REGISTER_CMD(DI_CMD_IPC, cmd_ipc);
