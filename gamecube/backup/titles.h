#pragma once
#include <gctypes.h>

typedef struct {
    u32 crc;
    const char *title;
} title_t;

extern const title_t titles[];
extern u32 title_count;
