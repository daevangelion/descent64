/* SPDX-License-Identifier: MIT */
#ifndef D64_WASM_STDINT_H
#define D64_WASM_STDINT_H

typedef signed char        int8_t;
typedef unsigned char      uint8_t;
typedef signed short       int16_t;
typedef unsigned short     uint16_t;
typedef signed int         int32_t;
typedef unsigned int       uint32_t;
typedef signed long long   int64_t;
typedef unsigned long long uint64_t;

typedef __INTPTR_TYPE__    intptr_t;
typedef __UINTPTR_TYPE__   uintptr_t;

typedef int64_t            intmax_t;
typedef uint64_t           uintmax_t;

#define INT8_MIN   (-128)
#define INT8_MAX   127
#define UINT8_MAX  255u

#define INT16_MIN  (-32768)
#define INT16_MAX  32767
#define UINT16_MAX 65535u

#define INT32_MIN  (-2147483647 - 1)
#define INT32_MAX  2147483647
#define UINT32_MAX 4294967295u

#define INT64_MIN  (-9223372036854775807LL - 1)
#define INT64_MAX  9223372036854775807LL
#define UINT64_MAX 18446744073709551615ULL

#define SIZE_MAX   UINT32_MAX

#define INT8_C(x)   (x)
#define UINT8_C(x)  (x##U)
#define INT16_C(x)  (x)
#define UINT16_C(x) (x##U)
#define INT32_C(x)  (x)
#define UINT32_C(x) (x##U)
#define INT64_C(x)  (x##LL)
#define UINT64_C(x) (x##ULL)

#endif /* D64_WASM_STDINT_H */
