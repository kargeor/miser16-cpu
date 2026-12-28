#include "test.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <stdarg.h>
static char out[80]; static int n; int putchar(int c) { out[n++] = c; UART = c; return c; }
static long sum(int count, ...) { va_list ap; va_start(ap, count); long s = 0; while (count--) { if (count & 1) s += va_arg(ap, long); else s += va_arg(ap, int); } va_end(ap); return s; }
// The recursive call must leave the caller's unconsumed arguments intact.
static int nested(int depth, ...) {
  va_list ap;
  va_start(ap, depth);
  int first = va_arg(ap, int);
  int middle = depth ? nested(depth - 1, depth, 10) : 0;
  int last = va_arg(ap, int);
  va_end(ap);
  return first + middle + last;
}
int main(void) {
  char b[20]; strcpy(b, "hello"); strcat(b, ", you"); check(strlen(b) == 10); check(!strcmp(b, "hello, you")); check(strcmp("abc", "abd") < 0); check(strcmp("b", "abd") > 0); check(!strncmp("abcd", "abxx", 2)); check(strchr(b, 'y') == b + 7); check(!strchr(b, 'q'));
  int x[6] = {1, 2, 3, 4, 5, 6}, y[6]; memcpy(y, x, sizeof x); check(!memcmp(x, y, 6)); memmove(x + 1, x, 5); check(x[1] == 1 && x[5] == 5); memmove(x, x + 1, 5); check(x[0] == 1 && x[4] == 5); memset(y, 7, 6); check(y[0] == 7 && y[5] == 7); check(memcmp(x, y, 6) < 0);
  check(abs(-5) == 5 && labs(-70000L) == 70000L); srand(3); int r = rand(); srand(3); check(rand() == r && rand() != r);
  check(sum(4, 100000L, 2, 300000L, 4) == 400006L);
  check(sum(2, sum(2, 70000L, 9), (int)sum(1, 13)) == 70022L);
  check(nested(2, 11, 7) == 41);
  printf("%d %u %x %c %s %ld %lu %lx%%", -32767 - 1, 65535u, 0xbeef, 'z', "str", -2147483647L, 4294967295ul, 0xdeadbeeful); out[n] = 0;
  check(!strcmp(out, "-32768 65535 beef z str -2147483647 4294967295 deadbeef%")); n = 0; puts("ok"); check(n == 3);
  return failures;
}
