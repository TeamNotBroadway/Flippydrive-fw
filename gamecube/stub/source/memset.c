/* 32-bit PowerPC reconstruction of the newlib routine at 0x81101478.
 * See third_party/newlib/COPYING.NEWLIB. Startup also defines _memset.
 * Use byte stores up to the next word boundary and for the final tail.
 * The makefile disables strict aliasing for the aligned word stores. */
#include <stddef.h>
#include <stdint.h>

void *memset(void *dest, int value, size_t length)
{
    unsigned char *p = dest;
    while ((uintptr_t)p & 3) {
        if (!length)
            return dest;
        *p++ = value;
        --length;
    }

    if (length >= 4) {
        uint32_t word = (unsigned char)value;
        word += word << 8;
        word += word << 16;

        uint32_t *q = (uint32_t *)p;
        while (length >= 16) {
            *q++ = word;
            *q++ = word;
            *q++ = word;
            *q++ = word;
            length -= 16;
        }
        while (length >= 4) {
            *q++ = word;
            length -= 4;
        }
        p = (unsigned char *)q;
    }
    while (length--)
        *p++ = value;
    return dest;
}
