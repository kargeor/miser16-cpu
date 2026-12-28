// Bare-metal ABI shared by both simulated machines.
#ifndef MISER_BENCH_PORT_H
#define MISER_BENCH_PORT_H

#include <stddef.h>
#include <stdint.h>

typedef uint8_t ee_u8;
typedef short ee_s16;
typedef unsigned short ee_u16;
typedef int32_t ee_s32;
typedef uint32_t ee_u32;
typedef uintptr_t ee_ptr_int;
typedef size_t ee_size_t;
typedef uint32_t CORE_TICKS;

#define align_mem(address) ((void *)(((uintptr_t)(address) + 3u) & ~(uintptr_t)3u))
#define MEM_METHOD MEM_STATIC
#define MEM_LOCATION "static RAM"
#define SEED_METHOD SEED_VOLATILE
#define MULTITHREAD 1
#define MAIN_HAS_NOARGC 1
#define MAIN_HAS_NORETURN 0

#ifdef __MISER16CPU__
#define COMPILER_VERSION "miser16cc"
#else
#define COMPILER_VERSION "GCC " __VERSION__
#endif

#define HAS_STDIO 0
#define HAS_PRINTF 0
#define HAS_FLOAT 0
#define HAS_C99 0

typedef struct {
    uint8_t active;
} core_portable;

extern ee_u32 default_num_contexts;
void portable_init(core_portable *context, int *argc, char **argv);
void portable_fini(core_portable *context);
int ee_printf(const char *format, ...);

#endif
