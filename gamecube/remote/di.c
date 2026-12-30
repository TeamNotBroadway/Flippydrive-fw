// Companion to dvd_custom_net_status in ../payload/source/flippy_ext.c.
#include <ogc/cache.h>
#include "remote.h"

enum { DI_SR, DI_CVR, DI_CMDBUF0, DI_CMDBUF1, DI_CMDBUF2, DI_MAR, DI_LENGTH, DI_CR };
enum { DI_START = 1, DI_DMA = 2, DI_WRITE = 4, DI_DEVICE_ERROR = 4 };
static vu32 *const di = (vu32 *)0xcc006000;

int dvd_enter_remote(void) {
    u8 request[32] __attribute__((aligned(32)));
    memset(request, 0xd9, sizeof(request));
    DCFlushRange(request, sizeof(request));

    di[DI_SR] = 0x2e;
    di[DI_CVR] = 0;
    di[DI_CMDBUF0] = 0xb5000015;
    di[DI_CMDBUF1] = 0;
    di[DI_CMDBUF2] = 0;
    di[DI_MAR] = (u32)request & 0x1fffffff;
    di[DI_LENGTH] = sizeof(request);
    di[DI_CR] = DI_WRITE | DI_DMA | DI_START;
    while (di[DI_CR] & DI_START) {}
    return !!(di[DI_SR] & DI_DEVICE_ERROR);
}
