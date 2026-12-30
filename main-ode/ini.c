// Reconstructed inih parser, based on the work of Ben Hoyt.
// Copyright (c) 2009, Ben Hoyt. See ../third_party/inih/LICENSE.txt (BSD-3-Clause).
#include <ctype.h>
#include <string.h>
#include <stdint.h>
#include "ini.h"

// The callback sees a section, key and value. Return the first error line,
// or zero if every record was accepted by the parser and callback.
struct str_stream {
    const char *ptr;
    size_t left;
};

typedef char *(*ini_reader)(char *, int, void *);

static char *strncpy0(char *dest, const char *src, size_t size)
{
    size_t i;
    for (i = 0; i < size - 1 && src[i]; i++)
        dest[i] = src[i];
    dest[i] = 0;
    return dest;
}

static char *rstrip(char *s)
{
    char *p = s + strlen(s);
    while (p > s && isspace((unsigned char)*--p))
        *p = 0;
    return s;
}

static char *lskip(char *s)
{
    while (*s && isspace((unsigned char)*s))
        s++;
    return s;
}

static char *find_chars(char *s, const char *chars)
{
    while (*s && !strchr(chars, *s))
        s++;
    return s;
}

char *ini_str_reader(char *str, int num, void *stream)
{
    struct str_stream *ctx = stream;
    const char *ptr = ctx->ptr;
    size_t left = ctx->left;
    char *strp = str;
    char c;
    if (left == 0 || num < 2)
        return NULL;
    while (num > 1 && left != 0) {
        c = *ptr++;
        left--;
        *strp++ = c;
        if (c == '\n')
            break;
        num--;
    }
    *strp = 0;
    ctx->ptr = ptr;
    ctx->left = left;
    return str;
}

int ini_parse_stream(ini_reader reader, void *stream, ini_handler handler, void *user)
{
    char line[200];
    char section[50] = "";
    char prev[50] = "";  // The release saves the previous key even with continuation disabled.
    int lineno = 0, error = 0;
    while (reader(line, 200, stream)) {
        char *start = line;
        lineno++;
        if (lineno == 1 && (uint8_t)start[0] == 0xef && (uint8_t)start[1] == 0xbb && (uint8_t)start[2] == 0xbf)
            start += 3;
        start = lskip(rstrip(start));
        if (strchr("#", *start)) {
            // Ignore comments and blank lines. strchr also finds the terminating NUL.
        } else if (*start == '[') {
            char *end = find_chars(start + 1, "]");
            if (*end == ']') {
                *end = 0;
                strncpy0(section, start + 1, 50);
                prev[0] = 0;
            } else if (!error) {
                error = lineno;
            }
        } else if (*start) {
            char *end = find_chars(start, "=:");
            if (*end == '=' || *end == ':') {
                *end = 0;
                char *name = rstrip(start);
                char *value = lskip(end + 1);
                rstrip(value);
                strncpy0(prev, name, 50);
                int r = handler(user, section, name, value);
                if (r == 0 && error == 0)
                    error = lineno;
            } else if (!error) {
                error = lineno;
            }
        }
    }
    return error;
}

int ini_parse_string(const char *str, ini_handler handler, void *user)
{
    struct str_stream s = { str, strlen(str) };
    return ini_parse_stream(ini_str_reader, &s, handler, user);
}
