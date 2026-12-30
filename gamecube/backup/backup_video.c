// backup.dol has two extra diagnostics between clearing and configuring the
// framebuffers. Keep all other GX and VI setup shared with the payload.
#include <gccore.h>

int backup_log(const char *fmt, ...);

#define VIDEO_Configure(mode) do {                  \
    backup_log("Framebuffer 0: %p\n", xfb[0]);       \
    backup_log("Framebuffer 1: %p\n", xfb[1]);       \
    VIDEO_Configure(mode);                           \
} while (0)

#include "../payload/source/video.c"
