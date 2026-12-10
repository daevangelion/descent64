/* SPDX-License-Identifier: MIT */
#ifndef D64_WASM_STDLIB_H
#define D64_WASM_STDLIB_H

#include <stddef.h>

void *malloc(size_t size);
void *calloc(size_t nmemb, size_t size);
void *realloc(void *ptr, size_t size);
void  free(void *ptr);

void  qsort(void *base, size_t nmemb, size_t size,
            int (*compar)(const void *, const void *));

int            abs(int j);
long           labs(long j);
int            atoi(const char *nptr);
long           atol(const char *nptr);
double         atof(const char *nptr);
long           strtol(const char *nptr, char **endptr, int base);
unsigned long  strtoul(const char *nptr, char **endptr, int base);
double         strtod(const char *nptr, char **endptr);

const char    *getenv(const char *name);
void           exit(int status);
void           abort(void);

#endif /* D64_WASM_STDLIB_H */
