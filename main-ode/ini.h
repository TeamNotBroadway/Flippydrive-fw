// inih interface. Copyright (c) 2009, Ben Hoyt. See ../third_party/inih/LICENSE.txt.
#pragma once

typedef int (*ini_handler)(void *, const char *, const char *, const char *);
int ini_parse_string(const char *str, ini_handler handler, void *user);
