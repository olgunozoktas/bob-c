#ifdef BOBC_WASM_FREESTANDING

#include "core/platform.h"
#include <stdarg.h>

/* =========================================================================
 * Freestanding WASM32 Linear-Memory Allocator, Libc & IEEE-754 Math Shim
 * Zero WASI imports, zero Node.js, works identically in scalar & SIMD128.
 * ========================================================================= */

extern unsigned char __heap_base;

/* Simple segregated free-list + bump allocator over wasm linear memory */
typedef struct blk_hdr {
    size_t size; /* payload size, 16-byte aligned */
    struct blk_hdr *next_free;
    uint32_t magic;
    uint32_t is_free;
} blk_hdr_t;

#define BLK_MAGIC 0xB0BCA11Cu
static uintptr_t g_heap_ptr = 0;
static uintptr_t g_heap_end = 0;
static blk_hdr_t *g_free_list = NULL;

static void heap_init(void) {
    if (g_heap_ptr == 0) {
        g_heap_ptr = ((uintptr_t)&__heap_base + 15u) & ~(uintptr_t)15u;
        g_heap_end = (uintptr_t)__builtin_wasm_memory_size(0) * 65536u;
    }
}

void *bobc_w_malloc(size_t n) {
    heap_init();
    if (n > (size_t)-64u - sizeof(blk_hdr_t)) return NULL;
    size_t sz = (n + 15u) & ~(size_t)15u;
    if (sz < 16u) sz = 16u;

    /* First-fit free list reuse (bounded search to keep alloc O(1) amortized) */
    blk_hdr_t **pp = &g_free_list;
    int steps = 0;
    while (*pp && steps < 64) {
        blk_hdr_t *b = *pp;
        if (b->size >= sz && b->size <= sz * 4u + 256u) {
            *pp = b->next_free;
            b->is_free = 0;
            b->next_free = NULL;
            return (void *)(b + 1);
        }
        pp = &b->next_free;
        steps++;
    }

    size_t total = sizeof(blk_hdr_t) + sz;
    if (g_heap_ptr > (uintptr_t)-1 - total) return NULL;
    if (g_heap_ptr + total > g_heap_end) {
        size_t need = g_heap_ptr + total - g_heap_end;
        if (need > (size_t)-65536u) return NULL;
        size_t pages = (need + 65535u) / 65536u;
        if (pages < 4u) pages = 4u;
        if (__builtin_wasm_memory_grow(0, pages) == (size_t)-1) return NULL;
        g_heap_end = (uintptr_t)__builtin_wasm_memory_size(0) * 65536u;
    }
    blk_hdr_t *b = (blk_hdr_t *)g_heap_ptr;
    g_heap_ptr += total;
    b->size = sz;
    b->next_free = NULL;
    b->magic = BLK_MAGIC;
    b->is_free = 0;
    return (void *)(b + 1);
}

void *bobc_w_calloc(size_t cnt, size_t sz) {
    if (cnt > 0 && sz > (size_t)-1 / cnt) return NULL;
    size_t total = cnt * sz;
    void *p = bobc_w_malloc(total);
    if (p && total) bobc_w_memset(p, 0, total);
    return p;
}

void bobc_w_free(void *p) {
    if (!p) return;
    blk_hdr_t *b = ((blk_hdr_t *)p) - 1;
    if (b->magic != BLK_MAGIC || b->is_free) return;
    b->is_free = 1;
    b->next_free = g_free_list;
    g_free_list = b;
}

void *bobc_w_realloc(void *p, size_t n) {
    if (!p) return bobc_w_malloc(n);
    blk_hdr_t *b = ((blk_hdr_t *)p) - 1;
    if (b->size >= n) return p;
    void *np = bobc_w_malloc(n);
    if (!np) return NULL;
    bobc_w_memcpy(np, p, b->size);
    bobc_w_free(p);
    return np;
}

void *bobc_w_memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst; const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0; i < n; ++i) d[i] = s[i];
    return dst;
}
void *bobc_w_memmove(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst; const uint8_t *s = (const uint8_t *)src;
    if (d < s) { for (size_t i = 0; i < n; ++i) d[i] = s[i]; }
    else { for (size_t i = n; i > 0; --i) d[i - 1] = s[i - 1]; }
    return dst;
}
void *bobc_w_memset(void *dst, int c, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    for (size_t i = 0; i < n; ++i) d[i] = (uint8_t)c;
    return dst;
}
int bobc_w_memcmp(const void *a, const void *b, size_t n) {
    const uint8_t *pa = (const uint8_t *)a, *pb = (const uint8_t *)b;
    for (size_t i = 0; i < n; ++i) if (pa[i] != pb[i]) return (int)pa[i] - (int)pb[i];
    return 0;
}
void *memchr(const void *s, int c, size_t n) {
    const uint8_t *p = (const uint8_t *)s;
    for (size_t i = 0; i < n; ++i) if (p[i] == (uint8_t)c) return (void *)(p + i);
    return NULL;
}
size_t bobc_w_strlen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
int bobc_w_strcmp(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return (unsigned char)*a - (unsigned char)*b;
}
int bobc_w_strncmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        if (a[i] != b[i] || !a[i]) return (unsigned char)a[i] - (unsigned char)b[i];
    }
    return 0;
}
char *bobc_w_strchr(const char *s, int c) {
    while (*s) { if (*s == (char)c) return (char *)s; s++; }
    return (c == 0) ? (char *)s : NULL;
}
char *bobc_w_strstr(const char *hay, const char *needle) {
    size_t nl = bobc_w_strlen(needle);
    if (nl == 0) return (char *)hay;
    for (const char *p = hay; *p; ++p) {
        if (bobc_w_strncmp(p, needle, nl) == 0) return (char *)p;
    }
    return NULL;
}
char *strcat(char *dst, const char *src) {
    char *d = dst + bobc_w_strlen(dst);
    while ((*d++ = *src++)) {}
    return dst;
}
int abs(int x) { return x < 0 ? -x : x; }
long long llround(double x) { return (long long)(x >= 0.0 ? (x + 0.5) : (x - 0.5)); }

/* Standard compiler builtins fallback */
#undef memcpy
#undef memmove
#undef memset
#undef strlen
void *memcpy(void *d, const void *s, size_t n) { return bobc_w_memcpy(d, s, n); }
void *memmove(void *d, const void *s, size_t n) { return bobc_w_memmove(d, s, n); }
void *memset(void *d, int c, size_t n) { return bobc_w_memset(d, c, n); }
size_t strlen(const char *s) { return bobc_w_strlen(s); }

double bobc_w_strtod(const char *s, char **endp) {
    const char *p = s;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    double sign = 1.0;
    if (*p == '-') { sign = -1.0; p++; }
    else if (*p == '+') p++;
    double val = 0.0;
    while (*p >= '0' && *p <= '9') { val = val * 10.0 + (*p - '0'); p++; }
    if (*p == '.') {
        p++;
        double scale = 0.1;
        while (*p >= '0' && *p <= '9') { val += (*p - '0') * scale; scale *= 0.1; p++; }
    }
    if (*p == 'e' || *p == 'E') {
        p++;
        int esign = 1, expv = 0;
        if (*p == '-') { esign = -1; p++; } else if (*p == '+') p++;
        while (*p >= '0' && *p <= '9') { expv = expv * 10 + (*p - '0'); p++; }
        double mul = 1.0;
        for (int k = 0; k < expv && k < 308; ++k) mul *= 10.0;
        val = (esign > 0) ? (val * mul) : (val / mul);
    }
    if (endp) *endp = (char *)p;
    return sign * val;
}

/* Minimal snprintf supporting %s %d %u %zu %f %g %.Nf %.Ng %% */
static void put_ch(char *buf, size_t cap, size_t *pos, char c) {
    if (*pos + 1 < cap) buf[*pos] = c;
    (*pos)++;
}
static void put_str(char *buf, size_t cap, size_t *pos, const char *s) {
    if (!s) s = "(null)";
    while (*s) put_ch(buf, cap, pos, *s++);
}
static void put_uint(char *buf, size_t cap, size_t *pos, uint64_t v) {
    char tmp[32]; int k = 0;
    if (v == 0) tmp[k++] = '0';
    else while (v > 0) { tmp[k++] = (char)('0' + (v % 10u)); v /= 10u; }
    while (k > 0) put_ch(buf, cap, pos, tmp[--k]);
}
static void put_hex(char *buf, size_t cap, size_t *pos, uint64_t v, bool upper) {
    const char *digs = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    char tmp[32]; int k = 0;
    if (v == 0) tmp[k++] = '0';
    else while (v > 0) { tmp[k++] = digs[v & 15u]; v >>= 4u; }
    while (k > 0) put_ch(buf, cap, pos, tmp[--k]);
}
static void put_float(char *buf, size_t cap, size_t *pos, double x, int prec, bool trim_zeros) {
    if (x < 0.0) { put_ch(buf, cap, pos, '-'); x = -x; }
    if (!bobc_w_isfinite(x)) { put_str(buf, cap, pos, "0"); return; }
    if (prec < 0) prec = 6;
    if (prec > 9) prec = 9;
    double mul = 1.0;
    for (int i = 0; i < prec; ++i) mul *= 10.0;
    uint64_t scaled = (uint64_t)(x * mul + 0.5);
    uint64_t ip = scaled / (uint64_t)mul;
    uint64_t fp = scaled % (uint64_t)mul;
    put_uint(buf, cap, pos, ip);
    if (prec > 0 && (!trim_zeros || fp > 0)) {
        char fbuf[16];
        for (int i = prec - 1; i >= 0; --i) { fbuf[i] = (char)('0' + (fp % 10u)); fp /= 10u; }
        int end = prec;
        if (trim_zeros) while (end > 0 && fbuf[end - 1] == '0') end--;
        if (end > 0) {
            put_ch(buf, cap, pos, '.');
            for (int i = 0; i < end; ++i) put_ch(buf, cap, pos, fbuf[i]);
        }
    }
}

int bobc_w_snprintf(char *buf, size_t cap, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    size_t pos = 0;
    for (const char *p = fmt; *p; ++p) {
        if (*p != '%') { put_ch(buf, cap, &pos, *p); continue; }
        p++;
        int prec = -1;
        while (*p >= '0' && *p <= '9') p++;
        if (*p == '.') { p++; prec = 0; while (*p >= '0' && *p <= '9') { prec = prec * 10 + (*p - '0'); p++; } }
        int l_cnt = 0;
        bool is_z = false;
        if (*p == 'z') { is_z = true; p++; }
        while (*p == 'l') { l_cnt++; p++; }
        if (*p == '%') put_ch(buf, cap, &pos, '%');
        else if (*p == 's') put_str(buf, cap, &pos, va_arg(ap, const char *));
        else if (*p == 'c') put_ch(buf, cap, &pos, (char)va_arg(ap, int));
        else if (*p == 'd' || *p == 'i') {
            int64_t v = (l_cnt >= 2) ? (int64_t)va_arg(ap, long long)
                      : (l_cnt == 1 ? (int64_t)va_arg(ap, long) : (int64_t)va_arg(ap, int));
            if (v < 0) { put_ch(buf, cap, &pos, '-'); put_uint(buf, cap, &pos, (uint64_t)(-(v + 1)) + 1u); }
            else put_uint(buf, cap, &pos, (uint64_t)v);
        } else if (*p == 'u' || *p == 'x' || *p == 'X') {
            uint64_t v = is_z ? (uint64_t)va_arg(ap, size_t)
                       : (l_cnt >= 2 ? (uint64_t)va_arg(ap, unsigned long long)
                       : (l_cnt == 1 ? (uint64_t)va_arg(ap, unsigned long) : (uint64_t)va_arg(ap, unsigned int)));
            if (*p == 'u') put_uint(buf, cap, &pos, v);
            else put_hex(buf, cap, &pos, v, *p == 'X');
        } else if (*p == 'f') {
            put_float(buf, cap, &pos, va_arg(ap, double), prec >= 0 ? prec : 6, false);
        } else if (*p == 'g') {
            put_float(buf, cap, &pos, va_arg(ap, double), prec >= 0 ? prec : 6, true);
        }
    }
    va_end(ap);
    if (cap > 0) buf[pos < cap ? pos : cap - 1] = '\0';
    return (int)pos;
}

void bobc_w_qsort(void *base, size_t nmemb, size_t size, int (*cmp)(const void *, const void *)) {
    uint8_t *b = (uint8_t *)base;
    uint8_t tmp[64];
    for (size_t i = 1; i < nmemb; ++i) {
        size_t j = i;
        while (j > 0 && cmp(b + (j - 1) * size, b + j * size) > 0) {
            for (size_t off = 0; off < size; off += 64) {
                size_t k = size - off < 64 ? size - off : 64;
                bobc_w_memcpy(tmp, b + (j - 1) * size + off, k);
                bobc_w_memcpy(b + (j - 1) * size + off, b + j * size + off, k);
                bobc_w_memcpy(b + j * size + off, tmp, k);
            }
            j--;
        }
    }
}

/* Pure IEEE-754 Math (uses wasm native f64.sqrt / f64.abs / f64.floor / f64.ceil) */
double bobc_w_fabs(double x)  { return __builtin_fabs(x); }
double bobc_w_sqrt(double x)  { return x > 0.0 ? __builtin_sqrt(x) : 0.0; }
double bobc_w_floor(double x) { return __builtin_floor(x); }
double bobc_w_ceil(double x)  { return __builtin_ceil(x); }
double bobc_w_round(double x) { return x >= 0.0 ? __builtin_floor(x + 0.5) : __builtin_ceil(x - 0.5); }
double bobc_w_fmod(double x, double y) { return y == 0.0 ? 0.0 : (x - __builtin_trunc(x / y) * y); }
int bobc_w_isfinite(double x) { return (x == x) && (x - x == 0.0); }

float fabsf(float x) { return __builtin_fabsf(x); }
float floorf(float x) { return __builtin_floorf(x); }
float ceilf(float x) { return __builtin_ceilf(x); }
float fminf(float a, float b) { return a < b ? a : b; }
float fmaxf(float a, float b) { return a > b ? a : b; }
float expf(float x) { return (float)bobc_w_exp((double)x); }

double bobc_w_sin(double x) {
    /* Range reduction to [-pi, pi] then 11th-order minimax/Taylor */
    const double two_pi = 6.283185307179586476925286766559;
    x = x - two_pi * __builtin_floor((x + BOBC_PI) / two_pi);
    if (x > BOBC_PI * 0.5) x = BOBC_PI - x;
    else if (x < -BOBC_PI * 0.5) x = -BOBC_PI - x;
    double x2 = x * x;
    return x * (1.0 - x2 * (1.0/6.0 - x2 * (1.0/120.0 - x2 * (1.0/5040.0 - x2 * (1.0/362880.0 - x2 / 39916800.0)))));
}
double bobc_w_cos(double x) { return bobc_w_sin(x + BOBC_PI * 0.5); }
double bobc_w_tan(double x) { double c = bobc_w_cos(x); return bobc_w_fabs(c) < 1e-15 ? 1e15 : bobc_w_sin(x) / c; }
double bobc_w_atan(double x) {
    bool neg = x < 0.0; if (neg) x = -x;
    bool inv = x > 1.0; if (inv) x = 1.0 / x;
    double r = 0.0;
    if (x > 0.2679491924311227) { /* tan(15 deg) reduction */
        double y = (x * 1.7320508075688772 - 1.0) / (1.7320508075688772 + x);
        double y2 = y * y;
        r = 0.5235987755982989 + y * (1.0 - y2 * (1.0/3.0 - y2 * (1.0/5.0 - y2 * (1.0/7.0 - y2 / 9.0))));
    } else {
        double x2 = x * x;
        r = x * (1.0 - x2 * (1.0/3.0 - x2 * (1.0/5.0 - x2 * (1.0/7.0 - x2 / 9.0))));
    }
    if (inv) r = BOBC_PI * 0.5 - r;
    return neg ? -r : r;
}
double bobc_w_atan2(double y, double x) {
    if (x > 0.0) return bobc_w_atan(y / x);
    if (x < 0.0 && y >= 0.0) return bobc_w_atan(y / x) + BOBC_PI;
    if (x < 0.0 && y < 0.0)  return bobc_w_atan(y / x) - BOBC_PI;
    if (y > 0.0) return  BOBC_PI * 0.5;
    if (y < 0.0) return -BOBC_PI * 0.5;
    return 0.0;
}
double bobc_w_asin(double x) {
    if (x >= 1.0) return BOBC_PI * 0.5;
    if (x <= -1.0) return -BOBC_PI * 0.5;
    return bobc_w_atan2(x, bobc_w_sqrt(1.0 - x * x));
}
double bobc_w_acos(double x) { return BOBC_PI * 0.5 - bobc_w_asin(x); }
double bobc_w_exp(double x) {
    if (x < -700.0) return 0.0;
    if (x > 700.0) return 1e300;
    const double ln2 = 0.69314718055994530942;
    int k = (int)__builtin_floor(x / ln2 + 0.5);
    double r = x - (double)k * ln2;
    double p = 1.0 + r * (1.0 + r * (0.5 + r * (1.0/6.0 + r * (1.0/24.0 + r * (1.0/120.0 + r / 720.0)))));
    if (k >= 0) { for (int i = 0; i < k && i < 1000; ++i) p *= 2.0; }
    else { for (int i = 0; i < -k && i < 1000; ++i) p *= 0.5; }
    return p;
}
double bobc_w_log(double x) {
    if (x <= 0.0) return -1e300;
    int k = 0;
    while (x >= 2.0) { x *= 0.5; k++; }
    while (x < 0.5)  { x *= 2.0; k--; }
    double y = (x - 1.0) / (x + 1.0);
    double y2 = y * y;
    double l = 2.0 * y * (1.0 + y2 * (1.0/3.0 + y2 * (1.0/5.0 + y2 * (1.0/7.0 + y2 * (1.0/9.0 + y2 / 11.0)))));
    return l + (double)k * 0.69314718055994530942;
}
double bobc_w_pow(double a, double b) {
    if (b == 0.0) return 1.0;
    if (a == 0.0) return 0.0;
    if (a < 0.0) {
        int ib = (int)b;
        if ((double)ib == b) {
            double r = bobc_w_exp(b * bobc_w_log(-a));
            return (ib & 1) ? -r : r;
        }
        return 0.0;
    }
    return bobc_w_exp(b * bobc_w_log(a));
}

/* Host-optional monotonic clock (returns 0 if JS doesn't supply one; JS measures wall-clock!) */
double bobc_w_now_ms(void) { return 0.0; }

#endif /* BOBC_WASM_FREESTANDING */
