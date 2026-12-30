#include "titles.h"

// Preserve release order. Duplicate CRCs use the first matching title.
const title_t titles[] = {
#include "titles.inc"
};
u32 title_count = sizeof titles / sizeof titles[0];
