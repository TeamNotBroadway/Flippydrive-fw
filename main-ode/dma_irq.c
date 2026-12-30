#include "hardware/dma.h"
#include "audio.h"
#include "di_internal.h"

// DMA_IRQ_0 handler (registered by di_worker): acknowledges every pending channel, then hands
// the audio and DI channels to their handlers.
void __not_in_flash_func(dma_irq0)(void)
{
    uint32_t ints = dma_hw->ints0;
    dma_hw->ints0 = ints;
    int a = aud_dma_a, b = aud_dma_b, d = di_dma_chan;
    bool audio_a = false, audio_b = false;
    if (a != -1 && (ints & (1u << a)))
        audio_a = true;
    if (b != -1 && (ints & (1u << b)))
        audio_b = true;
    bool di = false;
    if (d != -1 && (ints & (1u << d)))
        di = true;

    if (audio_a | audio_b)
        aud_dma_irq(ints);
    if (di)
        di_dma_irq();
}
