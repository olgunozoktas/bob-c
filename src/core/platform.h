#ifndef BOBC_PLATFORM_H
#define BOBC_PLATFORM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef BOBC_WASM_FREESTANDING
#include <stdarg.h>
/* Freestanding wasm32 libc & math shims (implemented in src/wasm/wasm_libc.c) */
void *bobc_w_malloc(size_t n);
void *bobc_w_calloc(size_t cnt, size_t sz);
void *bobc_w_realloc(void *p, size_t n);
void bobc_w_free(void *p);
void *bobc_w_memcpy(void *dst, const void *src, size_t n);
void *bobc_w_memmove(void *dst, const void *src, size_t n);
void *bobc_w_memset(void *dst, int c, size_t n);
int bobc_w_memcmp(const void *a, const void *b, size_t n);
void *memchr(const void *s, int c, size_t n);
char *strcat(char *dst, const char *src);
int abs(int x);
long long llround(double x);
float fabsf(float x);
float floorf(float x);
float ceilf(float x);
float fminf(float a, float b);
float fmaxf(float a, float b);
float expf(float x);
size_t bobc_w_strlen(const char *s);
int bobc_w_strcmp(const char *a, const char *b);
int bobc_w_strncmp(const char *a, const char *b, size_t n);
char *bobc_w_strchr(const char *s, int c);
char *bobc_w_strstr(const char *hay, const char *needle);
double bobc_w_strtod(const char *s, char **endp);
int bobc_w_snprintf(char *buf, size_t cap, const char *fmt, ...);
void bobc_w_qsort(void *base, size_t nmemb, size_t size, int (*cmp)(const void *, const void *));

double bobc_w_sin(double x);
double bobc_w_cos(double x);
double bobc_w_tan(double x);
double bobc_w_asin(double x);
double bobc_w_acos(double x);
double bobc_w_atan(double x);
double bobc_w_atan2(double y, double x);
double bobc_w_sqrt(double x);
double bobc_w_fabs(double x);
double bobc_w_floor(double x);
double bobc_w_ceil(double x);
double bobc_w_round(double x);
double bobc_w_fmod(double x, double y);
double bobc_w_exp(double x);
double bobc_w_log(double x);
double bobc_w_pow(double a, double b);
int bobc_w_isfinite(double x);
double bobc_w_now_ms(void);

#define malloc bobc_w_malloc
#define calloc bobc_w_calloc
#define realloc bobc_w_realloc
#define free bobc_w_free
#define memcpy bobc_w_memcpy
#define memmove bobc_w_memmove
#define memset bobc_w_memset
#define memcmp bobc_w_memcmp
#define strlen bobc_w_strlen
#define strcmp bobc_w_strcmp
#define strncmp bobc_w_strncmp
#define strchr bobc_w_strchr
#define strstr bobc_w_strstr
#define strtod bobc_w_strtod
#define snprintf bobc_w_snprintf
#define qsort bobc_w_qsort

#define sin bobc_w_sin
#define cos bobc_w_cos
#define tan bobc_w_tan
#define asin bobc_w_asin
#define acos bobc_w_acos
#define atan bobc_w_atan
#define atan2 bobc_w_atan2
#define sqrt bobc_w_sqrt
#define fabs bobc_w_fabs
#define floor bobc_w_floor
#define ceil bobc_w_ceil
#define round bobc_w_round
#define fmod bobc_w_fmod
#define exp bobc_w_exp
#define log bobc_w_log
#define pow bobc_w_pow
#undef isfinite
#define isfinite(x) bobc_w_isfinite((double)(x))

#define BOBC_NOW_MS() bobc_w_now_ms()

#else /* Hosted native C23 */
#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static inline double bobc_native_now_ms(void) {
    struct timespec ts;
    timespec_get(&ts, TIME_UTC);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec * 1e-6;
}
#define BOBC_NOW_MS() bobc_native_now_ms()
#endif

#ifndef BOBC_PI
#define BOBC_PI 3.14159265358979323846264338327950288
#endif

static inline double bobc_deg2rad(double deg) { return deg * (BOBC_PI / 180.0); }
static inline double bobc_rad2deg(double rad) { return rad * (180.0 / BOBC_PI); }
static inline double bobc_clamp(double x, double lo, double hi) {
    return x < lo ? lo : (x > hi ? hi : x);
}

#if defined(_MSC_VER)
#include <intrin.h>
#define BOBC_ATOMIC_STORE_U32(ptr, val) ((void)_InterlockedExchange((volatile long *)(ptr), (long)(val)))
#define BOBC_ATOMIC_LOAD_U32(ptr)       ((uint32_t)_InterlockedOr((volatile long *)(ptr), 0))
#define BOBC_ATOMIC_STORE_I32(ptr, val) ((void)_InterlockedExchange((volatile long *)(ptr), (long)(val)))
#define BOBC_ATOMIC_LOAD_I32(ptr)       ((int)_InterlockedOr((volatile long *)(ptr), 0))
#else
#define BOBC_ATOMIC_STORE_U32(ptr, val) __atomic_store_n((ptr), (val), __ATOMIC_RELAXED)
#define BOBC_ATOMIC_LOAD_U32(ptr)       __atomic_load_n((ptr), __ATOMIC_RELAXED)
#define BOBC_ATOMIC_STORE_I32(ptr, val) __atomic_store_n((ptr), (val), __ATOMIC_RELEASE)
#define BOBC_ATOMIC_LOAD_I32(ptr)       __atomic_load_n((ptr), __ATOMIC_ACQUIRE)
#endif

#endif /* BOBC_PLATFORM_H */
