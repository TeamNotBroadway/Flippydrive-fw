#pragma once
#include "pico/types.h"

void ioexp_read_output(void);
void ioexp_set_config(uint8_t config);
void io_expander_put(uint pin, bool value);
