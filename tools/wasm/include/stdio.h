/* SPDX-License-Identifier: MIT */
#ifndef D64_WASM_STDIO_H
#define D64_WASM_STDIO_H

#include <stddef.h>
#include <stdarg.h>

typedef struct d64_wasm_file FILE;

extern FILE *stdout;
extern FILE *stderr;

#ifndef EOF
#define EOF (-1)
#endif

int printf(const char *fmt, ...);
int fprintf(FILE *stream, const char *fmt, ...);
int vprintf(const char *fmt, va_list ap);
int vfprintf(FILE *stream, const char *fmt, va_list ap);
int snprintf(char *str, size_t size, const char *fmt, ...);
int vsnprintf(char *str, size_t size, const char *fmt, va_list ap);
int puts(const char *s);
int putchar(int c);

#endif /* D64_WASM_STDIO_H */
