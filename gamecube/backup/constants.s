/* Order the compiler's mergeable conversion, glyph and progress constants. */
.section .rodata.floats,"aM",@progbits,4
.balign 4
.global backup_floats
backup_floats:
.float 4503601774854144, 0, 4503599627370496, 31, 10, 0.001, 1, 0.85, 20
.float 0.5, -100, 1000, 640, 0.8, 0.0009765625, 1392, 340, 342
