#include <string.h>
#include "hardware/dma.h"
#include "di_internal.h"
#include "log.h"

// DMA the next len bytes of di_file to the DI state machine, 512 at a time. Supply zeros past EOF.
void __not_in_flash_func(di_stream_file)(uint32_t len)
{
    int ch = dma_claim_unused_channel(true);
    dma_channel_config c = dma_channel_get_default_config(ch);
    channel_config_set_dreq(&c, pio_get_dreq(pio0, sm_di, true));
    dma_channel_configure(ch, &c, &pio0->txf[sm_di], NULL, 0, false);
    if (len != 0) {
        uint8_t buf[512];
        do {
            uint32_t n = len > 512 ? 512 : len;
            UINT got;
            if (f_read(&di_file, buf, n, &got) != FR_OK) {
                LOG("DI", "FLASH READ ERROR\n");
                return;
            }
            if (got == 0) {
                got = n;
                memset(buf, 0, (int)n);
            }
            uint32_t words = (got + 3) >> 2;
            dma_channel_set_read_addr(ch, buf, false);
            len -= got;
            dma_channel_set_trans_count(ch, words, true);
            dma_channel_wait_for_finish_blocking(ch);
        } while (len != 0);
    }
    dma_channel_cleanup(ch);
    dma_channel_unclaim(ch);
}
