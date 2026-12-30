#pragma once
#include "esp_loader.h"

esp_loader_error_t connect_to_target(uint32_t higher_baudrate);
int esp_flash_start(uint32_t addr, uint32_t len, uint32_t block);
int esp_flash_write(uint32_t addr, void *data, uint32_t len);
void esp_flash_finish(void);
void loader_port_reset_target(void);
