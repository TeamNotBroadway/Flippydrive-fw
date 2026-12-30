#pragma once
#include "pico/stdlib.h"
#include "flippy.h"

// Request helpers pass the low byte of arg to the on-wire header.
int fileapi_status(uint8_t *buf, uint32_t arg);
int fileapi_net_disable(void);
int fileapi_net_status(uint8_t *buf);
int fileapi_fs_info(uint8_t *buf);
int fileapi_close(uint32_t arg);
int fileapi_readdir(uint8_t *buf, uint32_t arg);
int fileapi_open(struct fd_path_req *p);
int fileapi_rename(struct fd_rename_req *p);
int fileapi_write(uint8_t *p, uint32_t arg);
int fileapi_write_config(struct ipc_cfg_t *p);
int fileapi_net_presence(uint8_t *p);
int fileapi_net_remote(uint8_t *p);
int fileapi_unlink(struct fd_path_req *p);
int fileapi_mkdir(struct fd_path_req *p);
void fileapi_cache_invalidate(void);

bool fileapi_is_fd_present(int v);
bool fileapi_is_external_fd(int v);
int fileapi_read_buf(uint32_t pos, uint32_t len, void *buf, int fd);
void __not_in_flash_func(fileapi_cache_next)(void);
