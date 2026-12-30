#pragma once
#include <stddef.h>
#include <string.h>
#include "flippy_ext.h"

int dvd_enter_remote(void);

// Remote mode uses the first two words of the payload's reserved tail.
// The drive supplies little-endian counters to a big-endian CPU.
_Static_assert(sizeof(flippydrive_net_status_t) == 160, "DI transfer length");
_Static_assert(offsetof(flippydrive_net_status_t, pad) == 0x8c, "counter offset");

static inline u32 remote_sector_count(const flippydrive_net_status_t *status, int index) {
    u32 word;
    memcpy(&word, status->pad + index * sizeof(word), sizeof(word));
    return __builtin_bswap32(word);
}
