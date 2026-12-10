/* SPDX-License-Identifier: MIT */
#ifndef D64_WASM_MATH_H
#define D64_WASM_MATH_H

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define HUGE_VAL (__builtin_huge_val())
#define INFINITY (__builtin_inff())
#define NAN      (__builtin_nanf(""))

double fabs(double x);
float  fabsf(float x);
double floor(double x);
float  floorf(float x);
double ceil(double x);
float  ceilf(float x);
double round(double x);
float  roundf(float x);
long   lround(double x);
long long llround(double x);
double fmod(double x, double y);

double sqrt(double x);
float  sqrtf(float x);
double sin(double x);
float  sinf(float x);
double cos(double x);
float  cosf(float x);
double tan(double x);
double atan(double x);
double atan2(double y, double x);

double exp(double x);
float  expf(float x);
double log(double x);
float  logf(float x);
double pow(double x, double y);
float  powf(float x, float y);

#define isnan(x) __builtin_isnan(x)
#define isinf(x) __builtin_isinf(x)

#endif /* D64_WASM_MATH_H */
