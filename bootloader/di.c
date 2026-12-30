// Register handlers at startup and dispatch on the command byte.
#include "pico/stdlib.h"
#include "hardware/pio.h"
#include "bootloader.h"
#include "di.h"
#include "di.pio.h"

di_handler_t *cmd_handlers[256];

void __attribute__((noinline)) set_cmd_handler(int cmd, di_handler_t *handler)
{
    cmd_handlers[cmd] = handler;
}

int di_dispatch(uint32_t a, uint32_t b, uint32_t c)
{
    di_handler_t *handler = cmd_handlers[a >> 24];
    if (handler == NULL)
        return 1;
    handler(a, b, c);
    return 0;
}

void di_dir_sm_init(uint sm, uint offset, uint pin)
{
    pio_sm_config c = di_dir_program_get_default_config(offset);
    pio_sm_set_consecutive_pindirs(pio0, sm, pin, 4, false);
    c.pinctrl = (c.pinctrl & ~0x7c00u) | (pin << 10);
    pio_sm_init(pio0, sm, offset, &c);
    pio_sm_set_enabled(pio0, sm, true);
}

// Register DI handlers after register_fini and before crtbegin.o (0x2001a848).
#define REGISTER_CMD(id, op, handler)                                  \
    static void __attribute__((constructor(101))) register_##id(void)  \
    {                                                                  \
        set_cmd_handler(op, handler);                                  \
    }

REGISTER_CMD(e0, DI_CMD_REQUEST_ERROR, cmd_request_error);
REGISTER_CMD(e3, DI_CMD_STOP_MOTOR, cmd_motor_stop);
REGISTER_CMD(12, DI_CMD_INQUIRY, cmd_inquire);
REGISTER_CMD(ab, DI_CMD_SEEK, cmd_seek);
REGISTER_CMD(a8, DI_CMD_READ, cmd_read);
REGISTER_CMD(dc, DI_CMD_BYPASS, bypass_enter);
REGISTER_CMD(e4, DI_CMD_AUDIO_CONFIG, cmd_audio_config);
REGISTER_CMD(b4, DI_CMD_FD_STATUS, cmd_fd_status);
REGISTER_CMD(b3, DI_CMD_DOL_LIST, cmd_dol_list);
