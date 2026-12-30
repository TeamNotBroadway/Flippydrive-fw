// Commands specific to backup.dol. The remaining DI code is shared with the payload.
#include <stdint.h>
#include <string.h>
#include <gccore.h>
#include "cubeboot/flippy_sync.h"

enum { SR, COVER, CMD0, CMD1, CMD2, ADDRESS, LENGTH, CONTROL };
enum { START = 1, DMA = 2, WRITE = 4, ERROR = 4 };
static volatile u32 *const di = (volatile u32 *)0xcc006000;

// The payload polls the time base on each iteration. This version polls only DI.
int dvd_write_chunk(char *src, u32 offset, u32 len, u32 fd) {
    DCFlushRange(src, len);
    di[SR] = 0x2e;
    di[COVER] = 0;
    di[CMD0] = 0xb5000009 | ((fd & 0xff) << 16);
    di[CMD1] = offset;
    di[CMD2] = len;
    di[ADDRESS] = (u32)src & 0x1fffffff;
    di[LENGTH] = (len + 31) & ~31u;
    di[CONTROL] = WRITE | DMA | START;
    while (di[CONTROL] & START) {}
    return (di[SR] & ERROR) != 0;
}

// Same transfer as dvd_read, but allow the UI to run while waiting for the drive.
int dvd_read_yield(void *dst, unsigned len, uint64_t offset, unsigned fd) {
    if ((offset >> 2) > UINT32_MAX)
        return -1;

    di[SR] = 0x2e;
    di[COVER] = 0;
    di[CMD0] = 0xa8000000 | ((fd & 0xff) << 16);
    di[CMD1] = offset >> 2;
    di[CMD2] = len;
    di[ADDRESS] = (u32)dst & 0x1fffffff;
    di[LENGTH] = len;
    di[CONTROL] = DMA | START;
    while (di[CONTROL] & START)
        LWP_YieldThread();

    DCInvalidateRange(dst, len);
    return (di[SR] & ERROR) != 0;
}

int dvd_custom_rename(const char *old_path, const char *new_path) {
    GCN_ALIGNED(file_entry_t) request[2];
    // 0x80005cec really does discard r3, copy r4 into entry zero and only
    // terminate entry one. Preserve this apparent bug for comparison.
    (void)old_path;
    request[0].name[255] = 0;
    strncpy(request[0].name, new_path, 255);
    request[1].name[255] = 0;

    DCFlushRange(request, sizeof request);
    di[SR] = 0x2e;
    di[COVER] = 0;
    di[CMD0] = 0xb5000013;
    di[CMD1] = 0;
    di[CMD2] = 0;
    di[ADDRESS] = (u32)request & 0x1fffffff;
    di[LENGTH] = sizeof request;
    di[CONTROL] = WRITE | DMA | START;
    while (di[CONTROL] & START) {}
    return (di[SR] & ERROR) != 0;
}

void dvd_leave_bypass(void) {
    di[SR] = 0x2e;
    di[COVER] = 0;
    di[CMD0] = 0xdc000000;
    di[CMD1] = 0xe3f72bab;
    di[CMD2] = 0x72648977;
    di[ADDRESS] = 0;
    di[LENGTH] = 0;
    di[CONTROL] = START;
    while (di[CONTROL] & START) {}
}
