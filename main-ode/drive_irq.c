#include "audio.h"
#include "di_internal.h"
#include "log.h"

// DIR falling: restart the state machine. BRK rising: reset the bus. RESET level: drive reset.
void __not_in_flash_func(di_gpio_irq_cb)(uint gpio, uint32_t events)
{
    if (gpio == DI_PIN_DIR && (events & GPIO_IRQ_EDGE_FALL)) {
        di_sm_stop();
        sem_init(&fd_sem, 0, 1);
        di_sm_start();
        gpio_set_irq_enabled(DI_PIN_DIR, GPIO_IRQ_EDGE_FALL, false);
    }
    if (gpio == DI_PIN_BRK && (events & GPIO_IRQ_EDGE_RISE)) {
        di_sm_stop();
        sem_init(&fd_sem, 0, 1);
        gpio_put(DI_PIN_BRK, 0);
        gpio_set_dir(DI_PIN_BRK, GPIO_OUT);
        LOG("DI", "BRK received\n");
        busy_wait_ms(50);
        gpio_set_dir(DI_PIN_BRK, GPIO_IN);
        di_sm_start();
    }
    if (gpio == DI_PIN_RESET) {
        if (events & GPIO_IRQ_LEVEL_LOW) {
            gpio_set_irq_enabled(DI_PIN_RESET, GPIO_IRQ_LEVEL_LOW, false);
            di_sm_stop();
            sem_init(&fd_sem, 0, 1);
            di_state = 5;
            audio_streaming_abort();
            di_sm_start();
            LOG("DI", "Reset drive\n");
            gpio_set_irq_enabled(DI_PIN_RESET, GPIO_IRQ_LEVEL_HIGH, true);
        } else if (events & GPIO_IRQ_LEVEL_HIGH) {
            gpio_set_irq_enabled(DI_PIN_RESET, GPIO_IRQ_LEVEL_HIGH, false);
            gpio_set_irq_enabled(DI_PIN_RESET, GPIO_IRQ_LEVEL_LOW, true);
        }
    }
    gpio_acknowledge_irq(gpio, events);
}
