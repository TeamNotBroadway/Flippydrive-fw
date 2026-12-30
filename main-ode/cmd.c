#include "di_internal.h"
#include "ioexp.h"
#include "log.h"
#include "requests.h"

uint8_t link_stream_active;

void __not_in_flash_func(di_ack_error)(void)
{
    if (di_error_status != 0) {
        io_expander_put(2, true);
        di_error_status = 0;
    }
}

int __not_in_flash_func(cmd_seek)(uint32_t a, uint32_t offset, uint32_t len)
{
    uint32_t addr = offset << 2;
    LOG("DI", "SEEK 0x%08X\n", addr);
    if (di_state == 4) {
        di_error(DI_ERR_MOTOR_STOPPED);
        return 1;
    }
    pio_sm_put_blocking(pio0, sm_di, 0);
    (void)gpio_get_all();
    if (di_error_status != 0) {
        io_expander_put(2, true);
        di_error_status = 0;
    }
    return 0;
}

int __not_in_flash_func(cmd_read)(uint32_t a, uint32_t offset, uint32_t len)
{
    uint32_t addr = offset << 2;
    uint32_t fd = (a >> 16) & 0xff;
    len &= ~0x1fu;
    LOG("DI", "READ 0x%08X len 0x%X fd %u\n", addr, len, fd);
    if (len == 0) {
        di_error(DI_ERR_BAD_HANDLE);
        return 1;
    }
    if (di_state == 4) {
        di_error(DI_ERR_MOTOR_STOPPED);
        return 1;
    }
    if (fd == 0)
        fd = active_fs;
    if (!fileapi_is_fd_present(fd)) {
        LOG("DI", "READ INVALID FILE DESCRIPTOR %ul\n", fd);
        di_error(DI_ERR_BAD_HANDLE);
        return 1;
    }
    if (id_bitmap_test(fd))
        sleep_us(300);
    if (fileapi_is_external_fd(fd)) {
        link_stream_active = 1;
        if (di_stream_net(addr, len, sm_di, fd)) {
            LOG("DI", "READ ERROR\n");
            di_error(DI_ERR_READ);
            return 1;
        }
    } else {
        link_stream_active = 0;
        fs_result = f_lseek(&di_file, addr);
        if (fs_result) {
            LOG("DI", "READ FLASH SEEK ERROR\n");
            di_error(DI_ERR_READ);
            return 1;
        }
        di_stream_file(len);
    }
    if ((a & 0xc0) == 0x40)
        di_state = 0;
    di_ack_error();
    return 0;
}

int __not_in_flash_func(cmd_wkf)(uint32_t a, uint32_t b, uint32_t c)
{
    pio_sm_put_blocking(pio0, sm_di, 0);
    LOG("DI", "WKF IGNORED\n");
    di_error(DI_ERR_BAD_HANDLE);
    return 0;
}
