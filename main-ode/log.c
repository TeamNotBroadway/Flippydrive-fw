// Fixed pool of log buffers shared by both cores. Names are ours.
#include "pico/critical_section.h"
#include "log.h"

typedef struct {
    int used;
    char text[LOG_PREFIX_SIZE + LOG_TEXT_SIZE + 1];
} log_slot_t;

static critical_section_t cs_log;
static log_slot_t core1_log_slots[LOG_SLOTS];

void log_init(void)
{
    critical_section_init(&cs_log);
}

char *log_buf_reserve(void)
{
    critical_section_enter_blocking(&cs_log);
    for (int i = 0; i < LOG_SLOTS; i++) {
        if (!core1_log_slots[i].used) {
            core1_log_slots[i].used = 1;
            critical_section_exit(&cs_log);
            return core1_log_slots[i].text;
        }
    }
    critical_section_exit(&cs_log);
    return NULL;
}

void log_free(char *msg)
{
    critical_section_enter_blocking(&cs_log);
    for (int i = 0; i < LOG_SLOTS; i++) {
        if (msg == core1_log_slots[i].text) {
            core1_log_slots[i].used = 0;
            critical_section_exit(&cs_log);
            return;
        }
    }
    critical_section_exit(&cs_log);
}
