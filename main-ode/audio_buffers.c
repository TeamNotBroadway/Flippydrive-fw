#include "audio.h"

void __not_in_flash_func(audio_init_buffer_status)(void)
{
    for (int i = 0; i < AUD_BUFS; i++)
        audio_set_buffer_status(i, 0);
}

void __not_in_flash_func(audio_set_buffer_status)(uint8_t buf, uint8_t state)
{
    critical_section_enter_blocking(&aud_section);
    buf_state[buf] = state;
    critical_section_exit(&aud_section);
}
