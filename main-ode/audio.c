#include <string.h>
#include "pico/stdlib.h"
#include "pico/critical_section.h"
#include "hardware/pio.h"
#include "hardware/dma.h"
#include "log.h"
#include "main_ode.h"
#include <stdint.h>
#include "hardware/gpio.h"
#include "hardware/irq.h"
// DVD audio streaming: ADPCM read from the disc image in 0x1240-byte chunks, decoded into
// AUD_BUFS PCM buffers, played to AISD by PIO1's ai_program through two chained DMA
// channels. Names are ours; the log strings are the firmware's.

#define AUD_BUFS 9
#define AUD_CHUNK 0x1240
#define AUD_BUF_WORDS 0xff8

// The PCM buffers are the start of the ESP receive ring (both 0x20007178 in the original).
#define aud_pcm (*(uint32_t (*)[AUD_BUFS][AUD_BUF_WORDS])esp_rx.data)
uint8_t aud_file_buf[AUD_CHUNK];
volatile uint8_t aud_buf_state[AUD_BUFS];
volatile int aud_next_buf;
int aud_fd;
uint32_t aud_pos;
uint32_t aud_end;
uint32_t aud_cur_start;
uint32_t aud_cur_len;
uint32_t aud_loop_start;
uint32_t aud_last_len;
uint32_t aud_next_start;
uint32_t aud_next_len;
volatile int aud_playing;
volatile int aud_loop;
uint ai_sm;
int aud_dma_a = -1;  // .data in the original (0x20006758)
int aud_dma_b = -1;
critical_section_t aud_cs;
// RAM-resident DI audio commands: buffer config (0xE4) and audio status (0xE2). Names are ours.

extern uint di_sm;
extern uint32_t aud_pos, aud_cur_start, aud_cur_len, aud_loop_start;
extern void di_ack_error(void);
// RAM-resident audio DMA IRQ handler, AUDIO_SRC_CONFIG command, bitmap helpers and DI PIO setup. Names are ours.

extern volatile uint8_t aud_buf_state[AUD_BUFS];
extern volatile int aud_next_buf;
extern uint32_t aud_pos, aud_end, aud_cur_start, aud_cur_len, aud_loop_start, aud_last_len, aud_next_start, aud_next_len;
extern mutex_t aud_mutex;
extern uint ai_offset;
extern uint di_sm, di_offset;
void audio_dma_start(int buf);
void audio_dma_init(void);
void di_ack_error(void);
extern volatile int aud_playing, aud_loop;
extern volatile int aud_enabled;
extern uint ai_sm;
extern int aud_dma_a, aud_dma_b;
void audio_stop(void);

// Per-index bit table; the flag byte disables lookups (bit 0 of the table is treated as set).
extern uint8_t id_bitmap[];
extern uint8_t ipc_cfg_dirty;


static inline pio_sm_config ai_program_get_default_config(uint offset);
static inline void aud_dma_arm(uint ch, uint chain, int buf, uint32_t count);
void audio_stop(void);
void audio_reset(void);
int audio_poll(void);
void audio_dma_init(void);
void audio_dma_deinit(void);
int __not_in_flash_func(cmd_audio_config)(uint32_t a, uint32_t b, uint32_t c);

static inline pio_sm_config ai_program_get_default_config(uint offset)
{
    pio_sm_config c = pio_get_default_sm_config();
    sm_config_set_wrap(&c, offset + 3, offset + 9);
    return c;
}

static inline void aud_dma_arm(uint ch, uint chain, int buf, uint32_t count)
{
    dma_channel_config c = dma_get_channel_config(ch);
    channel_config_set_chain_to(&c, chain);
    dma_channel_configure(ch, &c, &pio1->txf[ai_sm], aud_pcm[buf], count, false);
}

// Fill every free PCM buffer, starting at aud_next_buf.
void audio_fill(void)
{
    int start = aud_next_buf;
    for (int i = start; i != start + AUD_BUFS; i++) {
        int b = i % AUD_BUFS;
        if (aud_buf_state[b] != 0)
            continue;
        uint32_t pos = aud_cur_start;
        uint32_t end = aud_end;
        uint32_t len, rest;
        if (pos + AUD_CHUNK < end) {
            len = AUD_CHUNK;
            rest = 0;
        } else {
            len = end - pos;
            rest = pos + AUD_CHUNK - end;
        }
        LOG("AUD", "reading from 0x%08X len 0x%08X into buf %d\n", aud_cur_start, len, b);
        aud_read(aud_cur_start, len, aud_file_buf, aud_fd);
        adpcm_decode(aud_file_buf, aud_pcm[b], len);
        aud_cur_start += len;
        if (pos + AUD_CHUNK >= end) {
            if (!aud_loop) {
                if (aud_next_start == 0) {
                    memset(&aud_pcm[b][len], 0, rest);
                    aud_last_len = len;
                    aud_set_buf_state(b, 2);
                    LOG("AUD", "track terminating at 0x%08X\n", aud_cur_start);
                    aud_playing = 0;
                    return;
                }
                uint32_t next = aud_next_start, next_len = aud_next_len;
                aud_loop_start = next;
                aud_pos = next;
                aud_cur_len = next_len;
                aud_cur_start = next;
                aud_end = next + next_len;
                aud_next_start = 0;
                aud_next_len = 0;
                adpcm_reset();
                aud_read(aud_cur_start, rest, aud_file_buf, aud_fd);
                LOG("AUD", "NEXT read from 0x%08X len 0x%08X\n", aud_cur_start, rest);
                adpcm_decode(aud_file_buf, &aud_pcm[b][len * 7 / 8], rest);
                aud_set_buf_state(b, 1);
                LOG("AUD", "track playing next at 0x%08X\n", aud_cur_start);
                aud_cur_start += rest;
            } else {
                aud_pos = aud_loop_start;
                aud_cur_start = aud_loop_start;
                adpcm_reset();
                aud_read(aud_cur_start, rest, aud_file_buf, aud_fd);
                LOG("AUD", "LOOP read from 0x%08X len 0x%08X\n", aud_cur_start, rest);
                adpcm_decode(aud_file_buf, &aud_pcm[b][len * 7 / 8], rest);
                aud_cur_start += rest;
                aud_set_buf_state(b, 1);
            }
        } else {
            aud_set_buf_state(b, 1);
        }
    }
}

void audio_stop(void)
{
    pio_sm_set_enabled(pio1, ai_sm, false);
    pio_sm_drain_tx_fifo(pio1, ai_sm);
    pio_sm_clear_fifos(pio1, ai_sm);
    pio_sm_restart(pio1, ai_sm);
    dma_channel_set_irq0_enabled(aud_dma_a, false);
    dma_channel_set_irq0_enabled(aud_dma_b, false);
    dma_channel_abort(aud_dma_a);
    dma_channel_abort(aud_dma_b);
    dma_channel_acknowledge_irq0(aud_dma_a);
    dma_channel_acknowledge_irq0(aud_dma_b);
    aud_next_buf = 0;
    aud_reset_bufs();
}

void audio_reset(void)
{
    aud_playing = 0;
    aud_enabled = 0;
    aud_loop = 0;
    audio_stop();
}

// Start playing buffer buf, with the next buffer queued on the other channel.
void audio_dma_start(int buf)
{
    uint32_t *next = (uint)(buf + 1) < AUD_BUFS ? aud_pcm[buf + 1] : aud_pcm[0];
    LOG("AUD", "enabling DMA\n");
    dma_channel_set_irq0_enabled(aud_dma_a, true);
    dma_channel_set_irq0_enabled(aud_dma_b, true);
    dma_channel_config c = dma_get_channel_config(aud_dma_b);
    channel_config_set_chain_to(&c, aud_dma_a);
    dma_channel_configure(aud_dma_b, &c, &pio1->txf[ai_sm], next, AUD_BUF_WORDS, false);
    c = dma_get_channel_config(aud_dma_a);
    channel_config_set_chain_to(&c, aud_dma_b);
    dma_channel_configure(aud_dma_a, &c, &pio1->txf[ai_sm], aud_pcm[buf], AUD_BUF_WORDS, true);
}

int audio_poll(void)
{
    if (!aud_playing)
        return 0;
    audio_fill();
    return 0;
}

REGISTER_CMD(DI_CMD_AUDIO_STREAM, cmd_audio_stream);

REGISTER_CMD(DI_CMD_AUDIO_STATUS, cmd_audio_status);

REGISTER_CMD(DI_CMD_AUDIO_CONFIG, cmd_audio_config);

void audio_dma_init(void)
{
    critical_section_init(&aud_cs);
    aud_dma_a = dma_claim_unused_channel(true);
    aud_dma_b = dma_claim_unused_channel(true);
    dma_channel_config c = dma_channel_get_default_config(aud_dma_a);
    channel_config_set_dreq(&c, pio_get_dreq(pio1, ai_sm, true));
    channel_config_set_chain_to(&c, aud_dma_b);
    dma_channel_configure(aud_dma_a, &c, &pio1->txf[ai_sm], aud_pcm[0], AUD_BUF_WORDS, false);
    c = dma_channel_get_default_config(aud_dma_b);
    channel_config_set_dreq(&c, pio_get_dreq(pio1, ai_sm, true));
    dma_channel_configure(aud_dma_b, &c, &pio1->txf[ai_sm], aud_pcm[1], AUD_BUF_WORDS, false);
}

void audio_dma_deinit(void)
{
    critical_section_deinit(&aud_cs);
    dma_channel_unclaim(aud_dma_a);
    dma_channel_unclaim(aud_dma_b);
}

int __not_in_flash_func(cmd_audio_config)(uint32_t a, uint32_t b, uint32_t c)
{
    sleep_ms(1);
    pio_sm_put_blocking(pio0, di_sm, 0);
    LOG("DI", "AUDIO_BUF_CONFIG 0x%08X\n", a);
    di_ack_error();
    return 0;
}

// a bits 17:16 select the field reported: 0 playing flag, 1 position, 2 start address, 3 length.
int __not_in_flash_func(cmd_audio_status)(uint32_t a, uint32_t b, uint32_t c)
{
    switch ((a & 0x3ffff) >> 16) {
    default: {
        uint32_t en = aud_enabled != 0;
        pio_sm_put_blocking(pio0, di_sm, en << 24);
        LOG("DI", "AUDIO_STATUS STATUS 0x%08X\n", en);
        break;
    }
    case 3:
        pio_sm_put_blocking(pio0, di_sm, __builtin_bswap32(aud_cur_len));
        LOG("DI", "AUDIO_STATUS LEN 0x%08X\n", aud_cur_len);
        break;
    case 1:
        pio_sm_put_blocking(pio0, di_sm, ((aud_pos >> 10) & 0xff00) | (aud_pos >> 26) | (((aud_pos >> 2) << 8) & 0xe00000));
        LOG("DI", "AUDIO_STATUS CUR_ADDR 0x%08X (read head 0x%08X)\n", (aud_pos >> 15) << 15, aud_cur_start);
        break;
    case 2: {
        uint32_t w = aud_loop_start >> 2;
        pio_sm_put_blocking(pio0, di_sm, (w << 24) | ((aud_loop_start >> 10) & 0xff00) | (aud_loop_start >> 26) | ((w << 8) & 0xff0000));
        LOG("DI", "AUDIO_STATUS START ADDR 0x%08X\n", aud_loop_start);
        break;
    }
    }
    di_ack_error();
    return 0;
}

// Runs from the DMA IRQ with the mask of channels that finished: advance to the next PCM buffer.
void __not_in_flash_func(aud_dma_irq)(uint32_t status)
{
    uint8_t st = aud_buf_state[aud_next_buf];
    int more = aud_loop | aud_next_start;
    if (2 == st) {
        if (likely(0 == more))
            aud_pos = aud_loop_start;
        aud_set_buf_state(aud_next_buf, 0);
        aud_enabled = 0;
        audio_stop();
        return;
    }
    int pos = AUD_CHUNK + aud_pos;
    aud_pos = pos;
    if (likely(more == 0 && pos >= aud_end))
        aud_pos = aud_loop_start;
    aud_set_buf_state(aud_next_buf, 0);
    aud_next_buf++;
    aud_next_buf = aud_next_buf % AUD_BUFS;
    int nb = (aud_next_buf + 1) % AUD_BUFS;
    if (aud_buf_state[nb] == 1) {
        uint32_t x = aud_dma_b, y = aud_dma_a;
        if (status & (1u << x))
            aud_dma_arm(x, y, nb, AUD_BUF_WORDS);
        if (status & (1u << y))
            aud_dma_arm(y, x, nb, AUD_BUF_WORDS);
    } else if (aud_buf_state[nb] == 2) {
        if (status & (1u << aud_dma_b))
            aud_dma_arm((uint32_t)aud_dma_b, aud_dma_b, nb, aud_last_len);
        if (status & (1u << aud_dma_a))
            aud_dma_arm(aud_dma_a, aud_dma_a, nb, aud_last_len);
    } else if (likely(aud_playing)) {
        (void)aud_enabled;
    }
}

// DI command 0xe4: bits 17:16 of a select the operation, b and c give the start and length of the
// track in 32 KiB units.
int __not_in_flash_func(cmd_audio_stream)(uint32_t a, uint32_t b, uint32_t c)
{
    uint32_t op = (a & 0x3ffff) >> 16;
    if (op - 2 < 2) {
        di_error(DI_ERR_BAD_HANDLE);
        return 1;
    }
    int32_t start = ((0x3fffffff & b) >> 13) * 0x8000;
    uint len = (c >> 15) * 0x8000;
    mutex_enter_blocking(&aud_mutex);
    if (1 == op) {
        aud_playing = 0;
        aud_enabled = 0;
        aud_loop = 0;
        audio_stop();
        LOG("DI", "AUDIO_SRC_CONFIG cancel playback\n");
    } else if (len == 0) {
        aud_loop = 0;
        LOG("DI", "AUDIO_SRC_CONFIG disable loop\n");
    } else if (!(0 == aud_playing)) {
        aud_next_start = start;
        aud_next_len = len;
        aud_loop = 0;
        LOG("DI", "AUDIO_SRC_CONFIG set next track\n");
    } else {
        if (aud_enabled != 0 && aud_loop == 0) {
            mutex_exit(&aud_mutex);
            di_error(0x52401);
            return 1;
        }
        aud_loop_start = start;
        aud_cur_start = start;
        aud_pos = start;
        aud_cur_len = len;
        aud_end = len + start;
        aud_loop = 1;
        aud_playing = 1;
        adpcm_reset();
        LOG("DI", "AUDIO_SRC_CONFIG enable\n");
        audio_stop();
        if (likely(aud_playing))
            audio_fill();
        unsigned sm = ai_sm;
        uint offset = ai_offset;
        pio_sm_config cfg = ai_program_get_default_config(offset);
        sm_config_set_out_pins(&cfg, 29, 1);
        sm_config_set_fifo_join(&cfg, PIO_FIFO_JOIN_TX);
        gpio_set_function(29, GPIO_FUNC_PIO1);
        pio_sm_set_consecutive_pindirs(pio1, sm, 29, 1, true);
        sm_config_set_out_shift(&cfg, false, false, 32);
        pio_sm_init(pio1, sm, offset, &cfg);
        pio_sm_exec(pio1, sm, 0xe020);
        pio_sm_set_enabled(pio1, sm, true);
        audio_dma_start(0);
        aud_enabled = 1;
    }
    mutex_exit(&aud_mutex);
    pio_sm_put_blocking(pio0, di_sm, 0);
    LOG("DI", "AUDIO_SRC_CONFIG OP:%d 0x%08X len 0x%X\n", op, start, len);
    di_ack_error();
    return 0;
}
