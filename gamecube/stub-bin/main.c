// The Disc Interface maps nine registers at DI (see stub.ld).
#include "ipc.h"

extern volatile uint32_t DI[9];

#define DVD_FLIPPY_FILEAPI_BASE 0xb5000000u
#define DI_START 1u

// The RP2040 acknowledges IPC_RESET before rebooting (main-ode/ipc.c).
// Pass the incoming r3 back to the PI reset sequence in start.S.
uint32_t _main(uint32_t reset_word)
{
    for (unsigned i = 0; i < 9; ++i)
        DI[i] = 0;

    DI[2] = DVD_FLIPPY_FILEAPI_BASE | IPC_RESET;
    DI[3] = IPC_MAGIC;
    DI[7] = DI_START;
    while (DI[7] & DI_START)
        ;
    return reset_word;
}
