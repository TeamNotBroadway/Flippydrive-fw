// The linker pools these literals with identical constants from the GX,
// video and menu code. GCC emits file-scope data in reverse definition order.
const float remote_half_pixel = 0.5f;
const float remote_glyph_height = 20.0f;
const float remote_glyph_advance = 0.85f;
const float remote_unit = 1.0f;
const float remote_glyph_inset = 0.001f;
const float remote_glyph_width = 10.0f;
const float remote_fallback_glyph = '?' - ' ';

// Biases subtracted when converting integer coordinates to floating point.
const float remote_unsigned_bias = 0x1p52f;
const float remote_origin = 0.0f;
const float remote_signed_bias = 0x1p52f + 0x1p31f;
