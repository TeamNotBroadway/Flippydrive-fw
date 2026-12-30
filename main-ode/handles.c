#include "di_internal.h"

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
