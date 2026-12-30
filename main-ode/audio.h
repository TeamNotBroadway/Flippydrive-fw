#pragma once
#include "pico/critical_section.h"
#include "main_ode.h"

// Nine PCM buffers occupy the first 0x23ee0 bytes of the shared receive ring.
#define AUD_BUFS 9
#define AUD_CHUNK 0x1240
#define AUD_BUF_WORDS 0xff8
#define aud_pcm (*(uint32_t (*)[AUD_BUFS][AUD_BUF_WORDS])data_from_esp.data)

extern volatile uint8_t buf_state[AUD_BUFS];
extern critical_section_t aud_section;
extern mutex_t aud_mutex;
extern volatile int aud_mode;
extern int aud_dma_a, aud_dma_b;
extern uint sm_ai, sm_ai_offset;

void audio_dma_init(void);
void audio_dma_shutdown(void);
void audio_dma_start(int buf);
void audio_dma_cancel(void);
void audio_streaming_abort(void);
void __not_in_flash_func(aud_dma_irq)(uint32_t status);
