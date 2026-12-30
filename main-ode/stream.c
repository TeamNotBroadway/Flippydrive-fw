#include "hardware/dma.h"
#include "audio.h"
#include "requests.h"
#include "di_internal.h"
#include "log.h"

// The pair of 16 KiB DMA buffers starts at 0x2002b058, just after the PCM buffers.
#define net_buf (data_from_esp.data + sizeof aud_pcm)
_Static_assert(sizeof aud_pcm + 2 * 0x4000 <= sizeof data_from_esp.data, "DMA buffers fit");

static uint32_t last_net_addr, last_net_len;
uint32_t net_readahead = 2;

void __not_in_flash_func(fileapi_cache_next)(void)
{
    mutex_enter_blocking(&link_mutex);
    mutex_enter_blocking(&qspi_flash_mutex);
    if (data_from_esp.active) {
        uint32_t rd = data_from_esp.rd;
        uint32_t wr = data_from_esp.wr;
        uint32_t len = wr - rd;
        if (len) {
            uint32_t done;
            uint32_t base = data_from_esp.base;
            done = 0;
            qspi_rx_data(data_from_esp.data + (rd - base), len, &done, 0);
            data_from_esp.rd += done;
        }
    }
    mutex_exit(&qspi_flash_mutex);
    mutex_exit(&link_mutex);
}

int __not_in_flash_func(di_stream_net)(uint32_t addr, uint32_t len, uint sm, uint32_t fd)
{
    // The branch hints and empty asm operands reproduce the release block order and registers.
#define NET_EXPECT(test, p) __builtin_expect_with_probability(!!(test), 1, p)
    dma_channel_config c;
    uint32_t ch;
    uint32_t mult;

    // IPC_OPEN stores FD_OPEN_NO_CACHE at 0x2003cd1d. The stream reads
    // that flag at 0x200048a6, independently of the FatFs result byte.
    if (active_fs != fd || unlikely(cache_disabled != 0) ||
        NET_EXPECT(aud_mode != 0, 0.13) || aud_running != 0 ||
        (data_from_esp.split ? 0x12800u : 0x16800u) < len) {
        ch = dma_claim_unused_channel(true);
        c = dma_channel_get_default_config(ch);
        channel_config_set_dreq(&c, pio_get_dreq(pio0, sm, true));
        dma_channel_configure(ch, &c, &pio0->txf[sm], NULL, 0, false);
        struct fd_req_hdr r = {
            .magic = ESP_REQ_MAGIC, .cmd = IPC_READ, .handle = fd,
            .offset = addr, .len = len,
        };
        mutex_enter_blocking(&link_mutex);
        mutex_enter_blocking(&qspi_flash_mutex);
        if (data_from_esp.wr != data_from_esp.rd) {
            data_from_esp.wr = data_from_esp.rd;
            qspi_abort_rx();
        }
        data_from_esp.active = 0;
        mutex_exit(&link_mutex);
        qspi_tx_data(&r, sizeof(r), len);
        LOG("FILE", "Imm request data\n");

        // Alternate two 16 KiB buffers so the next ESP read can overlap PIO.
        uint32_t done;
        uint8_t *imm = net_buf;
        qspi_rx_data(imm, len, &done, 1);
        unsigned buf = 0;
        __asm__("" : "+l"(buf) :: "memory");
        while (NET_EXPECT(len, 0.93)) {
            register uint32_t remaining __asm__("r6") = len;
            __asm__("" :: "r"(remaining));
            esp_dma_wait();
            uint32_t got = done;
            uint32_t words = got >> 2;
            dma_channel_set_read_addr(ch, imm + buf * 0x4000, false);
            buf ^= 1;
            dma_channel_set_trans_count(ch, words, true);
            len -= got;
            if (NET_EXPECT(len != 0, 0.25))
                qspi_rx_data(imm + buf * 0x4000, len, &done, 1);
            dma_channel_wait_for_finish_blocking(ch);
        }
        mutex_exit(&qspi_flash_mutex);
        dma_channel_cleanup(ch);
        dma_channel_unclaim(ch);
        LOG("FILE", "Transfer complete - Imm\n");
        return 0;
    }

    uint32_t next = last_net_addr + last_net_len;
    __asm__("" : "+l"(next) : "l"(addr));
    if (NET_EXPECT(addr != next, 0.55)) {
        mult = 2;
    } else {
        mult = 2 + net_readahead;
        uint32_t fit = 0x8000 / len;
        if (fit < mult)
            mult = fit;
        if (mult < 2)
            mult = 2;
    }
    net_readahead = mult;

    ch = dma_claim_unused_channel(true);
    c = dma_channel_get_default_config(ch);
    channel_config_set_dreq(&c, pio_get_dreq(pio0, sm, true));
    dma_channel_configure(ch, &c, &pio0->txf[sm], NULL, 0, false);
    mutex_enter_blocking(&link_mutex);

    // 0x20004948 samples mode, then split, then running if mode is zero.
    // Joining an existing split rechecks both volatile audio flags.
    int mode = aud_mode;
    unsigned split = data_from_esp.split;
    __asm__("" : "+l"(split), "+r"(mode) :: "r11");
    if ((NET_EXPECT(mode != 0, 0.05) || NET_EXPECT(aud_running != 0, 0.05)) && !split) {
        LOG("FILE", "Splitting cache area\n");
        data_from_esp.split = 1;
        goto refill;
    }
    if (NET_EXPECT(split != 0, 0.10) && aud_mode == 0 && aud_running == 0) {
        LOG("FILE", "Joining cache area\n");
        data_from_esp.split = 0;
        goto refill;
    }

    // Keep each comparison in low Thumb registers without reading either
    // bound until the preceding range check has passed.
#define NET_BOUND(value) __extension__ ({                         \
        uint32_t bound = (value);                                 \
        __asm__("" :: "l"(bound), "l"(addr));                     \
        bound;                                                    \
    })
    if (NET_EXPECT(!(data_from_esp.active && addr >= NET_BOUND(data_from_esp.base) &&
                     NET_BOUND(data_from_esp.wr - 3) >= addr), 0.46)) {
refill:
        mutex_enter_blocking(&qspi_flash_mutex);
        qspi_abort_rx();
        uint32_t max = data_from_esp.split ? 0x25000u : 0x2d000u;
        uint32_t total = len * mult;
        if (total >= max)
            total = max;
        total = total < 0x400 ? 0x400 : total;
        data_from_esp.base = addr;
        data_from_esp.wr = addr + total;
        data_from_esp.rd = addr;
        data_from_esp.active = 1;
        struct fd_req_hdr r = {
            .magic = ESP_REQ_MAGIC, .cmd = IPC_READ, .handle = active_fs,
            .offset = addr, .len = total,
        };
        qspi_tx_data(&r, sizeof(r), total);
        mutex_exit(&qspi_flash_mutex);
    }

    uint32_t left = len;
    uint32_t pos = addr;
    mutex_exit(&link_mutex);
    __asm__("" : "+l"(pos));

    // The outer test uses offsets within the current window. Once the
    // window is chosen, the inner loop waits for each DMA chunk by address.
    while (left) {
        mutex_enter_blocking(&link_mutex);
        uint32_t off = pos - data_from_esp.base;
        if (!NET_EXPECT(off < data_from_esp.rd - data_from_esp.base, 0.40)) {
            mutex_enter_blocking(&qspi_flash_mutex);
            if (likely(data_from_esp.active)) {
                uint32_t rd = data_from_esp.rd;
                uint32_t available = data_from_esp.wr - rd;
                if (available) {
                    uint32_t base = data_from_esp.base;
                    uint32_t done = 0;
                    qspi_rx_data(data_from_esp.data + (rd - base), available, &done, 0);
                    data_from_esp.rd += done;
                }
            }
            mutex_exit(&qspi_flash_mutex);
            mutex_exit(&link_mutex);
            continue;
        }
        uint32_t window = data_from_esp.wr - pos;
        // GCC reuses r8 for the span once the cache base is no longer live.
        __asm__ volatile("" ::: "r8");
        uint32_t span = left;
        if (window < span)
            span = window;
        mutex_exit(&link_mutex);

        while (NET_EXPECT(span != 0, 0.86)) {
            mutex_enter_blocking(&link_mutex);
            if (pos >= data_from_esp.rd) {
                mutex_enter_blocking(&qspi_flash_mutex);
                if (NET_EXPECT(data_from_esp.active, 0.80)) {
                    uint32_t rd = data_from_esp.rd;
                    uint32_t available = data_from_esp.wr - rd;
                    if (available) {
                        uint32_t base = data_from_esp.base;
                        uint32_t done = 0;
                        qspi_rx_data(data_from_esp.data + (rd - base), available, &done, 0);
                        data_from_esp.rd += done;
                    }
                }
                mutex_exit(&qspi_flash_mutex);
                mutex_exit(&link_mutex);
                continue;
            }
            uint32_t n = data_from_esp.rd - pos;
            if (left < n)
                n = left;
            mutex_exit(&link_mutex);
            if (NET_EXPECT(!n, 0.60))
                continue;

            dma_channel_wait_for_finish_blocking(ch);
            uint32_t words = n >> 2;
            dma_channel_set_read_addr(ch, data_from_esp.data + off, false);
            left -= n;
            off += n;
            pos += n;
            dma_channel_set_trans_count(ch, words, true);
            span -= n;
        }
        dma_channel_wait_for_finish_blocking(ch);
        if (NET_EXPECT(left == 0, 0.25))
            break;

        mutex_enter_blocking(&link_mutex);
        mutex_enter_blocking(&qspi_flash_mutex);
        qspi_abort_rx();
        uint32_t max = data_from_esp.split ? 0x25000u : 0x2d000u;
        uint32_t total = mult * left;
        if (total >= max)
            total = max;
        total = total < 0x400 ? 0x400 : total;
        data_from_esp.base = pos;
        data_from_esp.wr = pos + total;
        data_from_esp.rd = pos;
        data_from_esp.active = 1;
        struct fd_req_hdr r = {
            .magic = ESP_REQ_MAGIC, .cmd = IPC_READ, .handle = active_fs,
            .offset = pos, .len = total,
        };
        qspi_tx_data(&r, sizeof(r), total);
        mutex_exit(&qspi_flash_mutex);
        mutex_exit(&link_mutex);
    }
    dma_channel_cleanup(ch);
    dma_channel_unclaim(ch);
    last_net_addr = addr;
    last_net_len = len;
    return 0;
#undef NET_BOUND
#undef NET_EXPECT
}
