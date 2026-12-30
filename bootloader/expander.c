#include "hardware/i2c.h"
#include "expander.h"

void expander_set(uint8_t pin, bool on)
{
    mutex_enter_blocking(&expander_mutex);
    uint8_t mask = 1u << pin;
    if (on)
        expander_state = expander_state | mask;
    else
        expander_state = expander_state & (uint8_t)~mask;
    uint8_t buf[2] = {1, expander_state};
    i2c_write_blocking(i2c1, 0x20, buf, 2, false);
    mutex_exit(&expander_mutex);
}
