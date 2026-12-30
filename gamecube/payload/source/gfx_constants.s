# The first ten .rodata.cst4 entries in the release. Let the linker merge
# gfx.c's literals into this order and append video.c and main.c's own pools.
# 0.5 is first used by libogc, but already present here in the original.
    .section .rodata.cst4,"aMR",@progbits,4
    .balign 4
    .float 4503601774854144.0, 0.0, 4503599627370496.0  # integer conversion biases
    .float 31.0, 10.0, 0.001, 1.0, 0.85, 20.0, 0.5    # font layout
