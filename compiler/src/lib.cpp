#include "lib.hpp"
const char *clib_source = R"(
typedef unsigned int u; typedef unsigned long ul;
u __udiv(u, u); u __umod(u, u); u __mulhu(u, u);
int __sdiv(int a, int b) { u q = __udiv(a < 0 ? -a : a, b < 0 ? -b : b); return (a ^ b) < 0 ? -q : q; }
int __smod(int a, int b) { u r = __umod(a < 0 ? -a : a, b < 0 ? -b : b); return a < 0 ? -r : r; }
void __zero(int *p, int n) { do *p++ = 0; while (--n); }
void __copyc(int *d, const int *s, int n) { do *d++ = *s++; while (--n); }     // without the A register
ul __shl32(ul x, u n) { for (; n; n--) x += x; return x; }
ul __shr32(ul x, u n) {
  u lo = x, hi = x >> 16;
  for (; n; n--) { lo >>= 1; if (hi & 1) lo |= 0x8000; hi >>= 1; }
  return (ul)hi << 16 | lo;
}
long __sar32(long x, u n) {
  u lo = x; int hi = x >> 16;
  for (; n; n--) { lo >>= 1; if (hi & 1) lo |= 0x8000; hi >>= 1; }
  return (ul)(u)hi << 16 | lo;
}
#ifdef __MUL__
ul __umul32(u a, u b) { return (ul)__mulhu(a, b) << 16 | (u)(a * b); }
long __smul32(int a, int b) {
  u hi = __mulhu(a, b); if (a < 0) hi -= b; if (b < 0) hi -= a;
  return (ul)hi << 16 | (u)(a * b);
}
ul __mul32(ul a, ul b) {
  u al = a, bl = b;
  return (ul)(u)(__mulhu(al, bl) + (u)(a >> 16) * bl + (u)(b >> 16) * al) << 16 | (u)(al * bl);
}
#else
ul __umul32(u a, u b) {
  ul p = 0, x = a;
  // The last doubling is unused once the multiplier reaches zero.
  do { if (b & 1) p += x; if (!(b >>= 1)) break; x += x; } while (1);
  return p;
}
long __smul32(int a, int b) { long p = __umul32(a, b); if (a < 0) p -= (ul)(u)b << 16; if (b < 0) p -= (ul)(u)a << 16; return p; }
ul __mul32(ul a, ul b) {
  // The high by high product starts at bit 32, so only three terms survive.
  u al = a, bl = b;
  u cross = (u)(a >> 16) * bl + (u)(b >> 16) * al;
  return __umul32(al, bl) + ((ul)cross << 16);
}
#endif
static ul __rem32;
ul __udiv32(ul n, ul d) {
  ul r = 0; int i = 32;
  do {
    // Before the last step at most 31 dividend bits have been consumed.
    // The partial remainder therefore still fits after shifting left.
    r += r; r |= n >> 31; n += n;
    if (r >= d) { r -= d; ++n; }  // the preceding shift cleared bit zero
  } while (--i);
  __rem32 = r;
  return n;
}
ul __umod32(ul n, ul d) { __udiv32(n, d); return __rem32; }
long __sdiv32(long a, long b) { ul q = __udiv32(a < 0 ? -a : a, b < 0 ? -b : b); return (a ^ b) < 0 ? -q : q; }
long __smod32(long a, long b) { ul r = __umod32(a < 0 ? -a : a, b < 0 ? -b : b); return a < 0 ? -r : r; }

typedef unsigned int size_t;
void *memcpy(void *d, const void *s, size_t n) { int *p = d; const int *q = s; while (n) { *p++ = *q++; n--; } return d; }
void *memmove(void *d, const void *s, size_t n) {
  int *p = d; const int *q = s;
  if (p < q) { while (n) { *p++ = *q++; n--; } }
  else { p += n; q += n; while (n) { *--p = *--q; n--; } }
  return d;
}
void *memset(void *d, int c, size_t n) { int *p = d; while (n) { *p++ = c; n--; } return d; }
int memcmp(const void *a, const void *b, size_t n) {
  const unsigned *p = a, *q = b;
  for (; n; n--, p++, q++) if (*p != *q) return *p < *q ? -1 : 1;
  return 0;
}
size_t strlen(const char *s) { const char *p = s; while (*p) p++; return p - s; }
int strcmp(const char *a, const char *b) { while (*a && *a == *b) a++, b++; return (unsigned char)*a < (unsigned char)*b ? -1 : *a != *b; }
int strncmp(const char *a, const char *b, size_t n) { while (n && *a && *a == *b) a++, b++, n--; return !n ? 0 : (unsigned char)*a < (unsigned char)*b ? -1 : *a != *b; }
char *strcpy(char *d, const char *s) { char *p = d; while ((*p++ = *s++)) ; return d; }
char *strcat(char *d, const char *s) { char *p = d; while (*p) p++; while ((*p++ = *s++)) ; return d; }
char *strchr(const char *s, int c) { for (;; s++) { if (*s == (char)c) return (char *)s; if (!*s) return 0; } }
int abs(int x) { return x < 0 ? -x : x; }
long labs(long x) { return x < 0 ? -x : x; }
static u __seed = 1;
void srand(u s) { __seed = s; }
int rand(void) { __seed = __seed * 25173 + 13849; return __seed >> 1; }

int putchar(int c);
int puts(const char *s) { while (*s) putchar(*s++); putchar('\n'); return 0; }
static void __putu(u n, u base) { u q = n / base, d = n % base; if (q) __putu(q, base); putchar(d < 10 ? '0' + d : 'a' - 10 + d); }
static void __putul(ul n, u base) { char b[12]; int i = 0; do { u d = n % base; b[i++] = d < 10 ? '0' + d : 'a' - 10 + d; n /= base; } while (n); while (i) putchar(b[--i]); }
int printf(const char *f, ...) {
  int *ap; __builtin_va_start(ap, f);
  for (; *f; f++) {
    if (*f != '%') { putchar(*f); continue; }
    int l = 0;
    f++;
    if (*f == 'l') { l = 1; f++; }
    switch (*f) {
    case 'd': case 'i':
      if (l) { long v = *(long *)ap; ap += 2; if (v < 0) { putchar('-'); v = -v; } __putul(v, 10); }
      else { int v = *ap++; if (v < 0) { putchar('-'); v = -v; } __putu(v, 10); }
      break;
    case 'u': case 'x': {
      u base = *f == 'u' ? 10 : 16;
      if (l) { __putul(*(ul *)ap, base); ap += 2; } else __putu(*ap++, base);
      break;
    }
    case 'c': putchar(*ap++); break;
    case 's': { const char *s = *(const char **)ap; ap++; while (*s) putchar(*s++); break; }
    case 0: return 0;
    default: putchar(*f);
    }
  }
  return 0;
}
)";

const Header headers[] = {
{"stdint.h", R"(#pragma once
typedef signed int int16_t; typedef unsigned int uint16_t; typedef signed long int32_t; typedef unsigned long uint32_t;
#ifdef __CHAR8__
typedef signed char int8_t; typedef unsigned char uint8_t;
#endif
typedef signed int int_least8_t; typedef unsigned int uint_least8_t; typedef signed int int_least16_t; typedef unsigned int uint_least16_t;
typedef signed long int_least32_t; typedef unsigned long uint_least32_t;
typedef signed int int_fast8_t; typedef unsigned int uint_fast8_t; typedef signed int int_fast16_t; typedef unsigned int uint_fast16_t;
typedef signed long int_fast32_t; typedef unsigned long uint_fast32_t;
typedef int intptr_t; typedef unsigned int uintptr_t; typedef long intmax_t; typedef unsigned long uintmax_t;
#define INT16_MIN (-32767-1)
#define INT16_MAX 32767
#define UINT16_MAX 65535u
#define INT32_MIN (-2147483647L-1)
#define INT32_MAX 2147483647L
#define UINT32_MAX 4294967295ul
#define SIZE_MAX 65535u
#define INT16_C(x) x
#define UINT16_C(x) x##u
#define INT32_C(x) x##l
#define UINT32_C(x) x##ul
)"},
{"stddef.h", R"(#pragma once
typedef unsigned int size_t; typedef int ptrdiff_t; typedef int wchar_t;
#define NULL ((void *)0)
#define offsetof(t, m) __builtin_offsetof(t, m)
)"},
{"stdbool.h", "#pragma once\n#define bool _Bool\n#define true 1\n#define false 0\n"},
{"stdarg.h", R"(#pragma once
typedef __builtin_va_list va_list;
#define va_start(ap, last) __builtin_va_start(ap, last)
#define va_arg(ap, ty) __builtin_va_arg(ap, ty)
#define va_copy(d, s) __builtin_va_copy(d, s)
#define va_end(ap) __builtin_va_end(ap)
)"},
{"limits.h", R"(#pragma once
#define CHAR_BIT __CHAR_BIT__
#define SCHAR_MIN (-32767-1)
#define SCHAR_MAX 32767
#define UCHAR_MAX 65535u
#define CHAR_MIN (-32767-1)
#define CHAR_MAX 32767
#define SHRT_MIN (-32767-1)
#define SHRT_MAX 32767
#define USHRT_MAX 65535u
#define INT_MIN (-32767-1)
#define INT_MAX 32767
#define UINT_MAX 65535u
#define LONG_MIN (-2147483647L-1)
#define LONG_MAX 2147483647L
#define ULONG_MAX 4294967295ul
)"},
{"string.h", R"(#pragma once
#include <stddef.h>
void *memcpy(void *, const void *, size_t); void *memmove(void *, const void *, size_t); void *memset(void *, int, size_t);
int memcmp(const void *, const void *, size_t); size_t strlen(const char *); int strcmp(const char *, const char *);
int strncmp(const char *, const char *, size_t); char *strcpy(char *, const char *); char *strcat(char *, const char *); char *strchr(const char *, int);
)"},
{"stdlib.h", "#pragma once\n#include <stddef.h>\nint abs(int); long labs(long); int rand(void); void srand(unsigned);\n#define RAND_MAX 32767\n"},
{"stdio.h", "#pragma once\n#include <stddef.h>\nint putchar(int); /* write this one yourself */\nint puts(const char *); int printf(const char *, ...);\n"},
{nullptr, nullptr}};
