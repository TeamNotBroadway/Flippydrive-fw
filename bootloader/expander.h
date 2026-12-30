#pragma once
#include "bootloader.h"
#include "pico/mutex.h"

extern mutex_t expander_mutex;
extern uint8_t expander_state;
