// A constructor both images run last (final __init_array entry; main-ode 0x1008a830, bootloader
// 0x2000968c, linked after hardware_i2c). Nothing in either image reads the variable. Names
// are ours.
#include "hardware/clocks.h"

uint32_t sys_clk_hz;

static void __attribute__((constructor)) sys_clk_hz_init(void)
{
    sys_clk_hz = clock_get_hz(clk_sys);
}
