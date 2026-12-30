#include <string.h>
#include "pico/stdlib.h"
#include "pico/critical_section.h"
#include "hardware/pio.h"
#include "ai.pio.h"
#include "hardware/dma.h"
#include "log.h"
#include "requests.h"
#include "audio.h"
#include "di_internal.h"
#include <stdint.h>
#include "hardware/gpio.h"
#include "hardware/irq.h"
// DVD audio streaming: ADPCM read from the disc image in 0x1240-byte chunks, decoded into
// AUD_BUFS PCM buffers, played to AISD by PIO1's ai_program through two chained DMA
// channels. Names are ours; the log strings are the firmware's.

uint8_t decode_buffer[AUD_CHUNK];
volatile uint8_t buf_state[AUD_BUFS];
volatile int dac_next;
uint32_t aud_addr;
uint32_t aud_end;
uint32_t aud_cur_start;
uint32_t aud_play_len;
uint32_t aud_cycle_start;
uint32_t last_track_len;
uint32_t next_audio_addr;
uint32_t next_audio_len;
volatile int aud_mode;
int aud_repeat;
uint sm_ai;
int aud_dma_a = -1;  // .data in the original (0x20006758)
int aud_dma_b = -1;
critical_section_t aud_section;

static inline void aud_dma_arm(uint ch, uint chain, int buf, uint32_t count)
{
    dma_channel_config c = dma_get_channel_config(ch);
    channel_config_set_chain_to(&c, chain);
    dma_channel_configure(ch, &c, &pio1->txf[sm_ai], aud_pcm[buf], count, false);
}

// Fill every free PCM buffer, starting at dac_next.
// The branch weights and empty asm constraints reproduce the firmware's
// GCC 14.2 register allocation and stack layout.
void audio_process_buffers(void)
{
    int start = dac_next;
    for (int i = 0; i < AUD_BUFS; i++) {
        int b = (start + i) % AUD_BUFS;
        if (__builtin_expect_with_probability(buf_state[b] != 0, 1, 0.5))
            continue;
        uint32_t pos = aud_cur_start;
        uint32_t top = pos + AUD_CHUNK;
        uint32_t end = aud_end;
        uint32_t len = AUD_CHUNK, rest = 0;
        if (top >= end) {
            len = end - pos;
            rest = AUD_CHUNK + (int32_t)(pos - end);
        }
        LOG("AUD", "reading from 0x%08X len 0x%08X into buf %d\n", aud_cur_start, len, b);
        fileapi_read_buf(aud_cur_start, len, decode_buffer, active_fs);
        __asm__ ("" : : "h"(decode_buffer));
        adpcm_decode(decode_buffer, aud_pcm[b], len);
        aud_cur_start += len;
        if (__builtin_expect_with_probability(top >= end, 1, 0.5)) {
            if (__builtin_expect_with_probability(!aud_repeat, 1, 0.58)) {
                if (next_audio_addr != 0) {
                    aud_cycle_start = next_audio_addr;
                    aud_addr = next_audio_addr;
                    aud_play_len = next_audio_len;
                    aud_cur_start = next_audio_addr;
                    aud_end = next_audio_addr + next_audio_len;
                    next_audio_addr = 0;
                    next_audio_len = 0;
                    gc_adpcm_reset();
                    fileapi_read_buf(aud_cur_start, rest, decode_buffer, active_fs);
                    LOG("AUD", "NEXT read from 0x%08X len 0x%08X\n", aud_cur_start, rest);
                    adpcm_decode(decode_buffer, &aud_pcm[b][len * 7 / 8], rest);
                    audio_set_buffer_status(b, 1);
                    LOG("AUD", "track playing next at 0x%08X\n", aud_cur_start);
                    aud_cur_start += rest;
                } else {
                    // Keep the row in groups of eight PCM words until the final address calculation.
                    register uint32_t offset __asm__("r8") = len;
                    __asm__ ("" : "+r"(offset) : "l"((uint32_t)b * (AUD_BUF_WORDS / 8)));
                    memset(&aud_pcm[b][offset], 0, rest);
                    last_track_len = len;
                    audio_set_buffer_status(b, 2);
                    LOG("AUD", "track terminating at 0x%08X\n", aud_cur_start);
                    aud_mode = 0;
                    return;
                }
            } else {
                aud_addr = aud_cycle_start;
                aud_cur_start = aud_cycle_start;
                gc_adpcm_reset();
                fileapi_read_buf(aud_cur_start, rest, decode_buffer, active_fs);
                LOG("AUD", "LOOP read from 0x%08X len 0x%08X\n", aud_cur_start, rest);
                adpcm_decode(decode_buffer, &aud_pcm[b][len * 7 / 8], rest);
                aud_cur_start += rest;
                audio_set_buffer_status(b, 1);
            }
        } else {
            audio_set_buffer_status(b, 1);
        }
    }
}

void audio_dma_cancel(void)
{
    pio_sm_set_enabled(pio1, sm_ai, false);
    pio_sm_drain_tx_fifo(pio1, sm_ai);
    pio_sm_clear_fifos(pio1, sm_ai);
    pio_sm_restart(pio1, sm_ai);
    dma_channel_set_irq0_enabled(aud_dma_a, false);
    dma_channel_set_irq0_enabled(aud_dma_b, false);
    dma_channel_abort(aud_dma_a);
    dma_channel_abort(aud_dma_b);
    dma_channel_acknowledge_irq0(aud_dma_a);
    dma_channel_acknowledge_irq0(aud_dma_b);
    dac_next = 0;
    audio_init_buffer_status();
}

void audio_streaming_abort(void)
{
    aud_mode = 0;
    aud_running = 0;
    aud_repeat = 0;
    audio_dma_cancel();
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
    dma_channel_configure(aud_dma_b, &c, &pio1->txf[sm_ai], next, AUD_BUF_WORDS, false);
    c = dma_get_channel_config(aud_dma_a);
    channel_config_set_chain_to(&c, aud_dma_b);
    dma_channel_configure(aud_dma_a, &c, &pio1->txf[sm_ai], aud_pcm[buf], AUD_BUF_WORDS, true);
}

int audio_poll(void)
{
    if (!aud_mode)
        return 0;
    audio_process_buffers();
    return 0;
}

REGISTER_CMD(DI_CMD_AUDIO_STREAM, cmd_audio_stream);

REGISTER_CMD(DI_CMD_AUDIO_STATUS, cmd_audio_status);

REGISTER_CMD(DI_CMD_AUDIO_CONFIG, cmd_audio_config);

void audio_dma_init(void)
{
    critical_section_init(&aud_section);
    aud_dma_a = dma_claim_unused_channel(true);
    aud_dma_b = dma_claim_unused_channel(true);
    dma_channel_config c = dma_channel_get_default_config(aud_dma_a);
    channel_config_set_dreq(&c, pio_get_dreq(pio1, sm_ai, true));
    channel_config_set_chain_to(&c, aud_dma_b);
    dma_channel_configure(aud_dma_a, &c, &pio1->txf[sm_ai], aud_pcm[0], AUD_BUF_WORDS, false);
    c = dma_channel_get_default_config(aud_dma_b);
    channel_config_set_dreq(&c, pio_get_dreq(pio1, sm_ai, true));
    dma_channel_configure(aud_dma_b, &c, &pio1->txf[sm_ai], aud_pcm[1], AUD_BUF_WORDS, false);
}

void audio_dma_shutdown(void)
{
    critical_section_deinit(&aud_section);
    dma_channel_unclaim(aud_dma_a);
    dma_channel_unclaim(aud_dma_b);
}

int __not_in_flash_func(cmd_audio_config)(uint32_t a, uint32_t b, uint32_t c)
{
    sleep_ms(1);
    pio_sm_put_blocking(pio0, sm_di, 0);
    LOG("DI", "AUDIO_BUF_CONFIG 0x%08X\n", a);
    di_ack_error();
    return 0;
}

// a bits 17:16 select the field reported: 0 playing flag, 1 position, 2 start address, 3 length.
int __not_in_flash_func(cmd_audio_status)(uint32_t a, uint32_t b, uint32_t c)
{
    switch ((a & 0x3ffff) >> 16) {
    default: {
        uint32_t en = aud_running != 0;
        pio_sm_put_blocking(pio0, sm_di, en << 24);
        LOG("DI", "AUDIO_STATUS STATUS 0x%08X\n", en);
        break;
    }
    case 1:
        pio_sm_put_blocking(pio0, sm_di, ((aud_addr >> 10) & 0xff00) | (aud_addr >> 26) | (((aud_addr >> 2) << 8) & 0xe00000));
        LOG("DI", "AUDIO_STATUS CUR_ADDR 0x%08X (read head 0x%08X)\n", (aud_addr >> 15) << 15, aud_cur_start);
        break;
    case 2: {
        uint32_t w = aud_cycle_start >> 2;
        pio_sm_put_blocking(pio0, sm_di, (w << 24) | ((aud_cycle_start >> 10) & 0xff00) | (aud_cycle_start >> 26) | ((w << 8) & 0xff0000));
        LOG("DI", "AUDIO_STATUS START ADDR 0x%08X\n", aud_cycle_start);
        break;
    }
    case 3:
        pio_sm_put_blocking(pio0, sm_di, __builtin_bswap32(aud_play_len));
        LOG("DI", "AUDIO_STATUS LEN 0x%08X\n", aud_play_len);
        break;
    }
    di_ack_error();
    return 0;
}

// Runs from the DMA IRQ with the mask of channels that finished: advance to the next PCM buffer.
void __not_in_flash_func(aud_dma_irq)(uint32_t status)
{
    uint8_t st = buf_state[dac_next];
    uint32_t more = aud_repeat | next_audio_addr;
    if (st == 2) {
        if (!more)
            aud_addr = aud_cycle_start;
        audio_set_buffer_status(dac_next, 0);
        aud_running = 0;
        audio_dma_cancel();
        return;
    }
    aud_addr += AUD_CHUNK;
    if (likely(!more && aud_addr >= aud_end))
        aud_addr = aud_cycle_start;
    audio_set_buffer_status(dac_next, 0);
    dac_next++;
    // The firmware uses unsigned division for the current slot, signed for the lookahead.
    dac_next = (unsigned)dac_next % AUD_BUFS;
    int nb = (dac_next + 1) % AUD_BUFS;
    if (buf_state[nb] == 1) {
        uint32_t a = aud_dma_a, b = aud_dma_b;
        if (status & (1u << a))
            aud_dma_arm(a, b, nb, AUD_BUF_WORDS);
        if (status & (1u << b))
            aud_dma_arm(b, a, nb, AUD_BUF_WORDS);
    } else if (buf_state[nb] == 2) {
        if (status & (1u << aud_dma_a))
            aud_dma_arm(aud_dma_a, aud_dma_a, nb, last_track_len);
        if (status & (1u << aud_dma_b))
            aud_dma_arm(aud_dma_b, aud_dma_b, nb, last_track_len);
    } else if (aud_mode) {
        (void)aud_running;
    }
}

// DI command 0xe1. Bits 17:16 of a select the operation. Convert the start
// from words to bytes and round both start and length down to 32 KiB.
int __not_in_flash_func(cmd_audio_stream)(uint32_t a, uint32_t b, uint32_t c)
{
    uint32_t op = (a >> 16) & 3;
    if (op - 2 < 2) {
        di_error(DI_ERR_BAD_HANDLE);
        return 1;
    }
    uint32_t start = (b << 2) & ~0x7fffu;
    uint32_t len = c & ~0x7fffu;
    mutex_enter_blocking(&aud_mutex);
    if (op == 1) {
        audio_streaming_abort();
        LOG("DI", "AUDIO_SRC_CONFIG cancel playback\n");
    } else if (len == 0) {
        aud_repeat = 0;
        LOG("DI", "AUDIO_SRC_CONFIG disable loop\n");
    } else if (aud_mode != 0) {
        next_audio_addr = start;
        next_audio_len = len;
        aud_repeat = 0;
        LOG("DI", "AUDIO_SRC_CONFIG set next track\n");
    } else {
        if (aud_running && !aud_repeat) {
            mutex_exit(&aud_mutex);
            di_error(0x52401);
            return 1;
        }
        aud_cycle_start = start;
        aud_cur_start = start;
        aud_addr = start;
        aud_play_len = len;
        aud_end = len + start;
        aud_mode = 1;
        aud_repeat = 1;
        gc_adpcm_reset();
        LOG("DI", "AUDIO_SRC_CONFIG enable\n");
        audio_dma_cancel();
        audio_poll();
        unsigned sm = sm_ai;
        uint offset = sm_ai_offset;
        pio_sm_config cfg = ai_program_get_default_config(offset);
        sm_config_set_out_pins(&cfg, 29, 1);
        sm_config_set_fifo_join(&cfg, PIO_FIFO_JOIN_TX);
        gpio_set_function(29, GPIO_FUNC_PIO1);
        pio_sm_set_consecutive_pindirs(pio1, sm, 29, 1, true);
        sm_config_set_out_shift(&cfg, false, false, 32);
        pio_sm_init(pio1, sm, offset, &cfg);
        pio_sm_exec(pio1, sm, pio_encode_set(pio_x, 0));
        pio_sm_set_enabled(pio1, sm, true);
        audio_dma_start(0);
        aud_running = 1;
    }
    mutex_exit(&aud_mutex);
    pio_sm_put_blocking(pio0, sm_di, 0);
    LOG("DI", "AUDIO_SRC_CONFIG OP:%d 0x%08X len 0x%X\n", op, start, len);
    di_ack_error();
    return 0;
}
