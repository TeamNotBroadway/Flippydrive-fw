#include <stdint.h>
#include <string.h>
#include <ctype.h>
#include <stdio.h>
#include "pico/stdlib.h"
#include "pico/mutex.h"
#include "main_ode.h"
#include "log.h"
#include "flippy.h"
#include "pico/critical_section.h"
#include "hardware/pio.h"
#include "hardware/dma.h"
#include "hardware/gpio.h"

#include "hardware/uart.h"
#include "hardware/timer.h"
#include <stdbool.h>
#include "hardware/irq.h"
// Host-link request submit/helper commands and INI parser from main-ode. Names are ours.

#define REQ_MAGIC ESP_REQ_MAGIC

struct req { uint32_t magic; uint8_t cmd, arg; uint16_t pad; uint32_t w[6]; };

#define REQ_HDR(p, c) ((p)[4] = (c), ((struct fd_req_hdr *)(p))->magic = REQ_MAGIC)

struct str_stream { const char *ptr; size_t left; };

typedef char *(*ini_reader)(char *, int, void *);
typedef int (*ini_handler)(void *, const char *, const char *, const char *);

static char *strncpy0(char *dest, const char *src, size_t size) {
    size_t i;
    for (i = 0; i < size - 1 && src[i]; i++) dest[i] = src[i];
    dest[i] = 0;
    return dest;
}
static char *rstrip(char *s) {
    char *p = s + strlen(s);
    while (p > s && isspace((unsigned char)*--p)) *p = 0;
    return s;
}
static char *lskip(char *s) {
    while (*s && isspace((unsigned char)*s)) s++;
    return s;
}
static char *find_chars(char *s, const char *chars) {
    while (*s && !strchr(chars, *s)) s++;
    return s;
}
// RAM-resident functions of main-ode, second range: audio buffer state, ESP DMA transfers. Names are ours.

extern volatile uint8_t buf_state[9];
extern critical_section_t aud_section;

extern mutex_t link_mutex, qspi_flash_mutex;
struct esp_rx_buf esp_rx;
__attribute__((section(".mutex_array"))) mutex_t link_mutex;
extern uint sm_qspi_out, sm_qspi_out_status, sm_qspi_in;
extern uint sm_qspi_out_offset, sm_qspi_out_status_offset, sm_qspi_in_offset;
extern uint32_t qspi_dma_ch;
extern volatile uint32_t read_remaining;
extern bool esp_booted;
// RAM-resident DI read over the ESP link: direct transfer and the readahead cache. Names are ours.

extern uint8_t dir_res;
extern int active_fs;
extern volatile int aud_mode;
extern void esp_dma_wait(void);

// Byte after esp_rx.active: set while the first 0x8000 bytes of the ring belong to audio.
// Direct transfers use the part of the ring after the audio PCM buffers (0x2002b058).
#define net_buf (esp_rx.data + 0x23ee0)

struct __attribute__((packed)) net_req {
    uint32_t magic;
    uint8_t cmd, arg;
    uint8_t pad[2];
    uint32_t addr, len, rest[5];
};

static inline uint32_t net_imm_max(void)
{
    uint32_t whole = esp_rx.split == 0;
    return whole * 0x4000 + 0x12800;
}

static uint32_t net_last_addr, net_last_len;
uint32_t net_readahead = 2;

extern int di_dma_chan, aud_dma_a, aud_dma_b;
void aud_dma_irq(uint32_t status);
void di_dma_irq(void);
// RAM-resident audio DMA IRQ handler, AUDIO_SRC_CONFIG command, bitmap helpers and DI PIO setup. Names are ours.

#define AUD_BUFS 9
#define AUD_CHUNK 0x1240
#define AUD_BUF_WORDS 0xff8
#define aud_pcm (*(uint32_t (*)[AUD_BUFS][AUD_BUF_WORDS])esp_rx.data)

extern volatile uint8_t buf_state[AUD_BUFS];
extern volatile int dac_next;
extern uint32_t aud_addr, aud_end, aud_cur_start, aud_play_len, aud_loop_start, aud_last_len, aud_next_start, aud_next_len;
extern mutex_t aud_mutex;
extern uint sm_ai_offset;
extern uint sm_di, sm_di_offset;
void audio_dma_start(int buf);
void audio_dma_init(void);
void di_ack_error(void);
extern volatile int aud_mode, aud_repeat;
extern volatile int aud_running;
extern uint sm_ai;
extern int aud_dma_a, aud_dma_b;
void audio_stop(void);

// Per-index bit table; the flag byte disables lookups (bit 0 of the table is treated as set).
extern uint8_t fid_bitmap[];
extern uint8_t ipc_cfg_dirty;


__attribute__((noinline, noclone)) void req_submit(void *req, uint32_t req_len, uint8_t *buf, uint32_t len);
void req_clear_busy(void);
bool disc_valid(int v);
bool disc_is_file(int v);
int aud_read(uint32_t pos, uint32_t len, void *buf, int fd);
int req_status(uint8_t *buf, uint8_t arg);
int req_net_status(uint8_t *buf);
int req_fs_info(uint8_t *buf);
int req_close(uint8_t arg);
int req_readdir(uint8_t *buf, uint8_t arg);
int req_open(struct fd_path_req *p);
int req_rename(struct fd_rename_req *p);
int req_write(uint8_t *p, uint8_t arg);
int req_config_set(struct ipc_cfg_t *p);
int req_net_disable(void);
int req_presence(uint8_t *p);
int req_remote(uint8_t *p);
int req_unlink(struct fd_path_req *p);
int req_mkdir(struct fd_path_req *p);
char *ini_str_reader(char *str, int num, void *stream);
int ini_parse_stream(ini_reader reader, void *stream, ini_handler handler, void *user);
int ini_parse_string(const char *str, ini_handler handler, void *user);
void __not_in_flash_func(aud_reset_bufs)(void);
void __not_in_flash_func(aud_set_buf_state)(uint8_t buf, uint8_t state);
void __not_in_flash_func(id_bitmap_set)(uint32_t idx, int value);
bool __not_in_flash_func(id_bitmap_test)(uint8_t idx);
void __not_in_flash_func(flush_task)(void);
int __not_in_flash_func(di_stream_net)(uint32_t addr, uint32_t len, uint sm, uint32_t fd);

__attribute__((noinline, noclone)) void req_submit(void *req, uint32_t req_len, uint8_t *buf, uint32_t len) {
    mutex_t *fm = &qspi_flash_mutex;
    mutex_enter_blocking(&link_mutex);
    mutex_enter_blocking(fm);
    if (__builtin_expect(!!(esp_rx.wr != esp_rx.rd), 1)) {
        { __typeof__(esp_rx.rd) t761 = esp_rx.rd; esp_rx.wr = t761; }
        esp_drain();
    }
    uint32_t done;
    mutex_exit(&link_mutex);
    if (__builtin_expect(!!(qspi_send(req, req_len, len) == 0), 1)) {
        uint32_t zero = 0;
        done = 0;
        while (done < len) {
            uint32_t got;
            got = zero;
            esp_dma_read(buf + done, len - done, &got, 0);
            done += got;
        }
    }
    mutex_exit(fm);
}

void req_clear_busy(void) {
    mutex_enter_blocking(&link_mutex);
    esp_rx.active = 0;
    mutex_exit(&link_mutex);
}

bool disc_valid(int v)
{
    return v != 0;
}

bool disc_is_file(int v)
{
    return v != FD_HANDLE_FLASH;
}

int aud_read(uint32_t pos, uint32_t len, void *buf, int fd) {
    struct req r;
    r.magic = REQ_MAGIC; r.cmd = IPC_READ; r.w[0] = pos; r.w[1] = len; r.arg = fd;
    req_submit(&r, 32, buf, len);
    return 0;
}

int req_status(uint8_t *buf, uint8_t arg) {
    struct req r;
    r.magic = REQ_MAGIC; r.cmd = IPC_STATUS; r.arg = arg;
    req_submit(&r, 32, buf, 32);
    return 0;
}

int req_net_status(uint8_t *buf) {
    struct req r;
    r.magic = REQ_MAGIC; r.cmd = IPC_NET_STATUS;
    req_submit(&r, 32, buf, 160);
    return 0;
}

int req_fs_info(uint8_t *buf) {
    struct req r;
    r.magic = REQ_MAGIC; r.cmd = IPC_FS_INFO;
    req_submit(&r, 32, buf, 32);
    return 0;
}

int req_close(uint8_t arg) {
    struct req r;
    r.magic = REQ_MAGIC; r.cmd = IPC_CLOSE; r.arg = arg;
    req_submit(&r, 32, 0, 0);
    return 0;
}

int req_readdir(uint8_t *buf, uint8_t arg) {
    struct req r;
    r.magic = REQ_MAGIC; r.cmd = IPC_READDIR; r.arg = arg;
    req_submit(&r, 32, buf, 288);
    LOG("FILE", "READDIR complete\n");
    return 0;
}

int req_open(struct fd_path_req *p) {
    p->hdr.cmd = IPC_OPEN;
    p->hdr.magic = REQ_MAGIC;
    req_submit(p, 320, 0, 0);
    req_clear_busy();
    return 0;
}

int req_rename(struct fd_rename_req *p) {
    p->hdr.cmd = IPC_RENAME;
    p->hdr.magic = REQ_MAGIC;
    req_submit(p, 608, 0, 0);
    return 0;
}

int req_write(uint8_t *p, uint8_t arg) {
    REQ_HDR(p, IPC_WRITE);
    p[5] = arg;
    uint32_t len = ((struct fd_req_hdr *)p)->len + 32;
    if (len > 0x4000) len = 0x4000;
    req_submit(p, len, 0, 0);
    req_clear_busy();
    return 0;
}

int req_config_set(struct ipc_cfg_t *p) {
    REQ_HDR((uint8_t *)p, IPC_CONFIG_SET);
    req_submit(p, 256, 0, 0);
    return 0;
}

int req_net_disable(void) {
    struct req r;
    r.magic = REQ_MAGIC; r.cmd = IPC_NET_DISABLE;
    req_submit(&r, 32, 0, 0);
    return 0;
}

int req_presence(uint8_t *p) {
    REQ_HDR(p, IPC_PRESENCE);
    req_submit(p, 288, 0, 0);
    return 0;
}

int req_remote(uint8_t *p) {
    REQ_HDR(p, IPC_REMOTE);
    req_submit(p, 64, 0, 0);
    return 0;
}

int req_unlink(struct fd_path_req *p) {
    p->hdr.cmd = IPC_UNLINK;
    p->hdr.magic = REQ_MAGIC;
    req_submit(p, 320, 0, 0);
    return 0;
}

int req_mkdir(struct fd_path_req *p) {
    p->hdr.cmd = IPC_MKDIR;
    p->hdr.magic = REQ_MAGIC;
    req_submit(p, 320, 0, 0);
    return 0;
}

char *ini_str_reader(char *str, int num, void *stream) {
    struct str_stream *ctx = stream;
    const char *ptr = ctx->ptr;
    size_t left = ctx->left;
    char *strp = str;
    char c;
    if (left == 0 || num < 2) return NULL;
    while (num > 1 && left != 0) {
        c = *ptr++;
        left--;
        *strp++ = c;
        if (c == 10) break;
        num--;
    }
    *strp = 0;
    ctx->ptr = ptr;
    ctx->left = left;
    return str;
}

int ini_parse_stream(ini_reader reader, void *stream, ini_handler handler, void *user) {
    char line[200];
    char section[50] = "";
    char prev[50] = "";
    int lineno = 0, error = 0;
    while (reader(line, 200, stream)) {
        char *start = line;
        lineno++;
        if (lineno == 1 && (uint8_t)start[0] == 0xef && (uint8_t)start[1] == 0xbb && (uint8_t)start[2] == 0xbf)
            start += 3;
        start = lskip(rstrip(start));
        if (strchr("#", *start)) {
        } else if (*start == '[') {
            char *end = find_chars(start + 1, "]");
            if (*end == ']') {
                *end = 0;
                strncpy0(section, start + 1, 50);
                prev[0] = 0;
            } else if (!error) error = lineno;
        } else if (*start) {
            char *end = find_chars(start, "=:");
            if (*end == '=' || *end == ':') {
                *end = 0;
                char *name = rstrip(start);
                char *value = lskip(end + 1);
                rstrip(value);
                strncpy0(prev, name, 50);
                int r = handler(user, section, name, value);
                if (r == 0 && error == 0) error = lineno;
            } else if (!error) error = lineno;
        }
    }
    return error;
}

int ini_parse_string(const char *str, ini_handler handler, void *user) {
    struct str_stream s = { str, strlen(str) };
    return ini_parse_stream(ini_str_reader, &s, handler, user);
}

void __not_in_flash_func(aud_reset_bufs)(void)
{
    for (int i = 0; i < 9; i++)
        aud_set_buf_state(i, 0);
}

void __not_in_flash_func(aud_set_buf_state)(uint8_t buf, uint8_t state)
{
    critical_section_enter_blocking(&aud_section);
    buf_state[buf] = state;
    critical_section_exit(&aud_section);
}

void __not_in_flash_func(id_bitmap_set)(uint32_t idx, int value)
{
    uint32_t i = idx >> 3;
    uint8_t v = fid_bitmap[i];
    int bit = 1 << (idx & 7);
    if (value != 0)
        v |= bit;
    else
        v &= ~bit;
    fid_bitmap[i] = v;
}

bool __not_in_flash_func(id_bitmap_test)(uint8_t idx)
{
    if (ipc_cfg_dirty != 0)
        return false;
    int v = fid_bitmap[idx >> 3];
    unsigned bit = 1 << (idx & 7);
    if (idx == 0)
        return true;
    return (bit & v) != 0;
}

void __not_in_flash_func(flush_task)(void)
{
    mutex_enter_blocking(&link_mutex);
    mutex_enter_blocking(&qspi_flash_mutex);
    if (esp_rx.active) {
        uint32_t rd = esp_rx.rd;
        uint32_t wr = esp_rx.wr;
        uint32_t len = wr - rd;
        if (len) {
            uint32_t done;
            uint32_t base = esp_rx.base;
            done = 0;
            esp_dma_read(esp_rx.data + (rd - base), len, &done, 0);
            esp_rx.rd += done;
        }
    }
    mutex_exit(&qspi_flash_mutex);
    mutex_exit(&link_mutex);
}

int __not_in_flash_func(di_stream_net)(uint32_t addr, uint32_t len, uint sm, uint32_t fd)
{
    struct net_req r;
    dma_channel_config c;
    uint32_t ch;
    int mult;
    uint32_t done;

    if (active_fs != fd || dir_res != 0 || aud_mode != 0 || aud_running != 0 ||
        net_imm_max() < len)
        goto direct;

    if ((unlikely(!(addr == net_last_addr + net_last_len)))) {
        mult = 2;
    } else {
        uint32_t cur = net_readahead;
        mult = 2 + cur;
        int fit = 0x8000 / len;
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
    if (likely(aud_mode != 0 || aud_running != 0)) {
        if (unlikely(!esp_rx.split)) {
            LOG("FILE", "Splitting cache area\n");
            esp_rx.split = 1;
            goto refill;
        }
    }
    if (esp_rx.split != 0 && aud_mode == 0 && aud_running == 0) {
        LOG("FILE", "Joining cache area\n");
        esp_rx.split = 0;
        goto refill;
    }
    if (likely(!(esp_rx.active && esp_rx.base <= addr && addr <= esp_rx.wr - 3))) {
refill:
        mutex_enter_blocking(&qspi_flash_mutex);
        esp_drain();
        uint32_t whole = 0 == esp_rx.split;
        int32_t max = whole * 0x8000 + 0x25000;
        uint32_t total = len * mult;
        if (total > max)
            total = max;
        if (unlikely(total < 0x400))
            total = 0x400;
        esp_rx.base = addr;
        esp_rx.wr = addr + total;
        esp_rx.rd = addr;
        esp_rx.active = 1;
        memset((uint8_t *)&r + 6, 0, 26);
        r.magic = REQ_MAGIC; r.cmd = IPC_READ; r.arg = active_fs; r.addr = addr; r.len = total;
        qspi_send(&r, 32, total);
        mutex_exit(&qspi_flash_mutex);
    }
    int32_t left = len;

    uint32_t pos = addr;
    mutex_exit(&link_mutex);
    while (left) {
        int32_t off;
        for (;;) {
            mutex_enter_blocking(&link_mutex);
            off = pos - esp_rx.base;
            if (likely(off < esp_rx.rd - esp_rx.base))
                break;
            mutex_enter_blocking(&qspi_flash_mutex);
            if (unlikely(esp_rx.active)) {
                uint32_t rd = esp_rx.rd;
                if (unlikely(rd != esp_rx.wr)) {
                    done = 0;
                    esp_dma_read(esp_rx.data + (rd - esp_rx.base), esp_rx.wr - rd, &done, 0);
                    esp_rx.rd += done;
                }
            }
            mutex_exit(&qspi_flash_mutex);
            mutex_exit(&link_mutex);
        }
        uint32_t span = esp_rx.wr - pos;
        if (left < span)
            span = left;
        mutex_exit(&link_mutex);
        while (span) {
            unsigned n;
            do {
                for (;;) {
                    mutex_enter_blocking(&link_mutex);
                    if (pos < esp_rx.rd)
                        break;
                    mutex_enter_blocking(&qspi_flash_mutex);
                    if (likely(esp_rx.active != 0)) {
                        uint32_t rd = esp_rx.rd;
                        if (unlikely(rd != esp_rx.wr)) {
                            done = 0;
                            esp_dma_read(esp_rx.data + (rd - esp_rx.base), esp_rx.wr - rd, &done, 0);
                            esp_rx.rd += done;
                        }
                    }
                    mutex_exit(&qspi_flash_mutex);
                    mutex_exit(&link_mutex);
                }
                n = esp_rx.rd - pos;
                if (left < n)
                    n = left;
                mutex_exit(&link_mutex);
            } while (!n);
            dma_channel_wait_for_finish_blocking(ch);
            dma_channel_set_read_addr(ch, esp_rx.data + off, false);
            span -= n;
            dma_channel_set_trans_count(ch, n >> 2, true);
            off += n;
            left -= n;
            pos += n;
        }
        dma_channel_wait_for_finish_blocking(ch);
        if (0 == left)
            break;
        mutex_enter_blocking(&link_mutex);
        mutex_enter_blocking(&qspi_flash_mutex);
        esp_drain();
        uint32_t whole = 0 == esp_rx.split;
        unsigned total = mult * left;
        uint32_t max = whole * 0x8000 + 0x25000;
        if (total > max)
            total = max;
        if (total < 0x400)
            total = 0x400;
        esp_rx.base = pos;
        esp_rx.wr = pos + total;
        esp_rx.rd = pos;
        esp_rx.active = 1;
        memset((uint8_t *)&r + 6, 0, 26);
        r.magic = REQ_MAGIC; r.cmd = IPC_READ; r.arg = active_fs; r.addr = pos; r.len = total;
        qspi_send(&r, 32, total);
        mutex_exit(&qspi_flash_mutex);
        mutex_exit(&link_mutex);
    }
    dma_channel_cleanup(ch);
    dma_channel_unclaim(ch);
    net_last_addr = addr;
    net_last_len = len;
    return 0;

direct:;
    ch = dma_claim_unused_channel(true);
    c = dma_channel_get_default_config(ch);
    channel_config_set_dreq(&c, pio_get_dreq(pio0, sm, true));
    dma_channel_configure(ch, &c, &pio0->txf[sm], NULL, 0, false);
    memset((uint8_t *)&r + 6, 0, 26);
    r.magic = REQ_MAGIC; r.cmd = IPC_READ; r.arg = fd; r.addr = addr; r.len = len;
    mutex_enter_blocking(&link_mutex);
    mutex_enter_blocking(&qspi_flash_mutex);
    if (esp_rx.rd != esp_rx.wr) {
        esp_rx.wr = esp_rx.rd;
        esp_drain();
    }
    esp_rx.active = 0;
    mutex_exit(&link_mutex);
    qspi_send(&r, 32, len);
    LOG("FILE", "Imm request data\n");
    esp_dma_read(net_buf, len, &done, 1);
    int buf = 0;
    if (len != 0) {
        do {
            esp_dma_wait();
            dma_channel_set_read_addr(ch, net_buf + buf * 0x4000, false);
            buf ^= 1;
            len -= done;
            dma_channel_set_trans_count(ch, done >> 2, true);
            if (0 != len)
                esp_dma_read(net_buf + buf * 0x4000, len, &done, 1);
            dma_channel_wait_for_finish_blocking((int)ch);
        } while (len);
    }
    mutex_exit(&qspi_flash_mutex);
    dma_channel_cleanup(ch);
    dma_channel_unclaim(ch);
    LOG("FILE", "Transfer complete - Imm\n");
    return 0;
}

// DMA_IRQ_0 handler (registered by di_worker): acknowledges every pending channel, then hands
// the audio and DI channels to their handlers. Name ours.
void __not_in_flash_func(dma_irq0)(void)
{
    uint32_t ints = dma_hw->ints0;
    dma_hw->ints0 = ints;
    int a = aud_dma_a, d = di_dma_chan, b = aud_dma_b;
    if (a != -1 && (ints & (1u << a))) {
        if (d != -1 && (ints & (1u << d)))
            goto both;
        aud_dma_irq(ints);
        return;
    }
    if (b != -1) {
        uint32_t bm = ints & (1u << b);
        if (d != -1 && (ints & (1u << d))) {
            if (bm)
                goto both;
            goto di;
        }
        if (bm)
            aud_dma_irq(ints);
        return;
    }
    if (d != -1 && (ints & (1u << d)))
        goto di;
    return;
both:
    aud_dma_irq(ints);
di:
    di_dma_irq();
}
