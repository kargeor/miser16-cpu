// One execution context, no OS. The timer runs at one tick per CPU clock.
#include "coremark.h"
#include <stdarg.h>

#if VALIDATION_RUN
#define INPUT_SEED 0x3415
#elif PERFORMANCE_RUN
#define INPUT_SEED 0
#else
#error Select a performance or validation build
#endif

volatile ee_s32 seed1_volatile = INPUT_SEED;
volatile ee_s32 seed2_volatile = INPUT_SEED;
volatile ee_s32 seed3_volatile = 0x66;
volatile ee_s32 seed4_volatile = ITERATIONS;
volatile ee_s32 seed5_volatile = 0;
ee_u32 default_num_contexts = 1;

void portable_init(core_portable *context, int *argc, char **argv) {
    context->active = 1;
}

void portable_fini(core_portable *context) {
    context->active = 0;
}

#ifdef __MISER16CPU__
#define SERIAL (*(volatile uint16_t *)0xc001u)
static CORE_TICKS counter(void) {
    // The low read snapshots the upper half, including across rollover.
    uint16_t low = *(volatile uint16_t *)0xc010u;
    uint16_t high = *(volatile uint16_t *)0xc011u;
    return ((uint32_t)high << 16) | low;
}
#else
// The RV32 bus decodes reads and writes to the same address separately.
#define SERIAL (*(volatile uint32_t *)0x80000000u)
static CORE_TICKS counter(void) {
    return *(volatile uint32_t *)0x80000000u;
}
#endif

static CORE_TICKS begin_ticks, end_ticks;

void start_time(void) { begin_ticks = counter(); }
void stop_time(void) { end_ticks = counter(); }
CORE_TICKS get_time(void) { return end_ticks - begin_ticks; }
secs_ret time_in_secs(CORE_TICKS ticks) { return ticks / 1000000UL; }

// Only the integer build's output formats are needed. Formatting runs
// outside the measured interval and the host computes rates from raw ticks.
static void number(uint32_t value, unsigned radix, unsigned width) {
    char digits[10];
    unsigned count = 0;
    do {
        unsigned digit = value % radix;
        digits[count++] = digit < 10 ? '0' + digit : 'a' + digit - 10;
        value /= radix;
    } while (value);
    while (count < width) digits[count++] = '0';
    while (count) SERIAL = digits[--count];
}

int ee_printf(const char *format, ...) {
    va_list args;
    va_start(args, format);
    while (*format) {
        if (*format != '%') {
            SERIAL = *format++;
            continue;
        }
        ++format;
        if (*format == 's') {
            const char *text = va_arg(args, const char *);
            while (*text) SERIAL = *text++;
        } else if (*format == 'l') {
            ++format;
            number(va_arg(args, unsigned long), 10, 0);
        } else if (*format == '0') {
            format += 2;  // %04x
            number(va_arg(args, unsigned), 16, 4);
        } else {
            number(va_arg(args, unsigned), 10, 0);
        }
        ++format;
    }
    va_end(args);
    return 0;
}
