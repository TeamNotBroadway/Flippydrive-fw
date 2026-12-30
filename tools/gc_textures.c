/* Convert the GameCube boot menu, remote and backup textures without a TPL template.
 *
 * cc -std=c99 -O2 tools/gc_textures.c -lpng -o build/texture/gc_textures
 * gc_textures decode font.tpl font.png [font.scf]
 * gc_textures encode font.png font.tpl
 *
 * Keep the original dimensions. The optional gxtexconv script goes beside
 * the PNG for comparison with r88. Use this encoder for exact RGB5A3 output.
 * For lossless editing, preserve RGB under transparent pixels in the font,
 * and keep logo alpha 254 (A3=7) distinct from 255 (opaque RGB555).
 */
#include <png.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { RGB5A3 = 5, RGBA8 = 6, HEADER = 64 };
struct texture {
    const char *name;
    unsigned width, height, format;
};

static const struct texture textures[] = {
    {"font", 960, 16, RGBA8},
    {"logo", 380, 32, RGB5A3},
    {"logo", 400, 32, RGB5A3},
};

static void fail(const char *path, const char *message)
{
    fprintf(stderr, "%s: %s\n", path, message);
    exit(EXIT_FAILURE);
}

static const struct texture *identify(const char *path, unsigned w, unsigned h)
{
    for (size_t i = 0; i < sizeof textures / sizeof *textures; ++i)
        if (textures[i].width == w && textures[i].height == h)
            return &textures[i];
    fail(path, "expected 960x16 (font), 380x32 or 400x32 (logo)");
    return NULL;
}

static unsigned read16(const uint8_t *p)
{
    return (p[0] << 8) | p[1];
}

static void write16(uint8_t *p, unsigned v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = v & 255;
}

static void write32(uint8_t *p, uint32_t v)
{
    write16(p, v >> 16);
    write16(p + 2, v & 0xffff);
}

/* One image, no palette or mipmaps, clamp both axes, linear filtering.
 * Remaining bytes including padding to the next 32-byte boundary are zero. */
static void make_header(uint8_t *p, const struct texture *t)
{
    memset(p, 0, HEADER);
    write32(p, 0x0020af30);   /* TPL magic */
    write32(p + 4, 1);        /* image count */
    write32(p + 8, 12);       /* descriptor table */
    write32(p + 12, 20);      /* image header */
    write16(p + 20, t->height);
    write16(p + 22, t->width);
    write32(p + 24, t->format);
    write32(p + 28, HEADER);  /* pixel data */
    write32(p + 40, 1);       /* minification filter */
    write32(p + 44, 1);       /* magnification filter */
}

static void unpack_rgb5a3(unsigned v, uint8_t *p)
{
    if (v & 0x8000) {
        for (int c = 0; c < 3; ++c) {
            unsigned n = (v >> (10 - 5*c)) & 31;
            p[c] = (uint8_t)((n << 3) | (n >> 2));
        }
        p[3] = 255;
    } else {
        p[0] = ((v >> 8) & 15) * 17;
        p[1] = ((v >> 4) & 15) * 17;
        p[2] = (v & 15) * 17;
        /* Both A3=7 and RGB555 display as opaque. Reserve PNG alpha 254
         * for the former so even 0x7000 and 0x8000 remain distinct.
         * gxtexconv r88 maps alpha >= 224 to RGB555, losing that bit. */
        unsigned a = v >> 12;
        p[3] = (uint8_t)(a == 7 ? 254 : a * 255 / 7);
    }
}

static unsigned pack_rgb5a3(const uint8_t *p)
{
    if (p[3] == 255)
        return 0x8000 | (p[0] >> 3) << 10 | (p[1] >> 3) << 5 | (p[2] >> 3);
    return (p[3] >> 5) << 12 | (p[0] >> 4) << 8 | (p[1] >> 4) << 4 | (p[2] >> 4);
}

/* GX stores 4x4 tiles. RGBA8 splits each tile into AR and GB planes. */
static void convert(const struct texture *t, uint8_t *tile, uint8_t *rgba, int encode)
{
    for (unsigned y = 0; y < t->height; y += 4) {
        for (unsigned x = 0; x < t->width; x += 4) {
            for (unsigned i = 0; i < 16; ++i) {
                uint8_t *p = rgba + 4 * ((y + i/4) * t->width + x + i%4);
                uint8_t *q = tile + 2*i;
                if (t->format == RGB5A3) {
                    if (encode)
                        write16(q, pack_rgb5a3(p));
                    else
                        unpack_rgb5a3(read16(q), p);
                } else if (encode) {
                    q[0] = p[3];
                    q[1] = p[0];
                    q[32] = p[1];
                    q[33] = p[2];
                } else {
                    p[0] = q[1];
                    p[1] = q[32];
                    p[2] = q[33];
                    p[3] = q[0];
                }
            }
            tile += t->format == RGBA8 ? 64 : 32;
        }
    }
}

static FILE *open_file(const char *path, const char *mode)
{
    FILE *f = fopen(path, mode);
    if (!f) {
        perror(path);
        exit(EXIT_FAILURE);
    }
    return f;
}

static void write_scf(const char *path, const char *png, const struct texture *t)
{
    const char *base = strrchr(png, '/');
    FILE *f = open_file(path, "w");
    if (fprintf(f, "<filepath=\"%s\" id=\"%s\" colfmt=%u />\n",
                base ? base + 1 : png, t->name, t->format) < 0 || fclose(f))
        fail(path, "could not write gxtexconv script");
}

int main(int argc, char **argv)
{
    int encode = argc == 4 && !strcmp(argv[1], "encode");
    if (!encode && !((argc == 4 || argc == 5) && !strcmp(argv[1], "decode"))) {
        fprintf(stderr, "usage: %s decode IN.tpl OUT.png [OUT.scf]\n"
                        "       %s encode IN.png OUT.tpl\n", argv[0], argv[0]);
        return EXIT_FAILURE;
    }
    const char *in = argv[2], *out = argv[3];
    if (!strcmp(in, out) || (argc == 5 && (!strcmp(in, argv[4]) || !strcmp(out, argv[4]))))
        fail(in, "input and output paths must be distinct");

    png_image image = { .version = PNG_IMAGE_VERSION };
    const struct texture *t;
    uint8_t header[HEADER];
    FILE *f = NULL;
    if (encode) {
        if (!png_image_begin_read_from_file(&image, in))
            fail(in, image.message);
        t = identify(in, image.width, image.height);
    } else {
        f = open_file(in, "rb");
        if (fread(header, 1, HEADER, f) != HEADER)
            fail(in, "truncated TPL header");
        t = identify(in, read16(header + 22), read16(header + 20));
        image.width = t->width;
        image.height = t->height;
    }

    image.format = PNG_FORMAT_RGBA;
    size_t size = t->width * t->height * (t->format == RGBA8 ? 4 : 2);
    uint8_t *rgba = malloc(PNG_IMAGE_SIZE(image));
    uint8_t *tpl = malloc(HEADER + size);
    if (!rgba || !tpl)
        fail(in, "out of memory");
    make_header(tpl, t);
    if (encode) {
        if (!png_image_finish_read(&image, NULL, rgba, 0, NULL))
            fail(in, image.message);
        convert(t, tpl + HEADER, rgba, 1);
        f = open_file(out, "wb");
        if (fwrite(tpl, 1, HEADER + size, f) != HEADER + size || fclose(f))
            fail(out, "could not write TPL");
    } else {
        if (memcmp(header, tpl, HEADER))
            fail(in, "unsupported TPL header");
        if (fread(tpl + HEADER, 1, size, f) != size || fgetc(f) != EOF || ferror(f))
            fail(in, "incorrect TPL data size or read error");
        fclose(f);
        convert(t, tpl + HEADER, rgba, 0);
        if (!png_image_write_to_file(&image, out, 0, rgba, 0, NULL))
            fail(out, image.message);
        if (argc == 5)
            write_scf(argv[4], out, t);
    }
    png_image_free(&image);
    free(rgba);
    free(tpl);
    return EXIT_SUCCESS;
}
