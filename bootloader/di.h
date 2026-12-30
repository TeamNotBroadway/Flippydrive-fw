#pragma once
#include "bootloader.h"

void di_dir_sm_init(unsigned sm, unsigned offset, unsigned pin);
int di_dispatch(uint32_t a, uint32_t b, uint32_t c);

di_handler_t cmd_fd_status, cmd_dol_list;
