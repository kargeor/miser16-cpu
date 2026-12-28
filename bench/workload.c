// The timed interval starts and ends on writes to the same 16-bit port.
// Both targets generate the input in RAM before sending the start marker.
#include <stdint.h>

#ifdef __MISER16CPU__
#define OUTPUT (*(volatile uint16_t *)0xc004u)
#else
#define OUTPUT (*(volatile uint16_t *)0x80004004u)
#endif

#ifdef SUM32

static volatile uint32_t samples[128];

int main(void) {
    uint32_t value = 0x13876543ul;
    for (unsigned i = 0; i < 128; ++i) {
        samples[i] = value;
        value += 0x9e3779b9ul;
    }

    OUTPUT = 0x55aau;
    uint32_t sum = 0;
    for (unsigned i = 0; i < 128; ++i) sum += samples[i];
    OUTPUT = sum >> 16;
    OUTPUT = (uint16_t)sum;
    for (;;) {}
}

#else

// Each low octet is a sample. Use the same word layout on both machines.
static volatile uint16_t samples[256];
#ifdef CRC32
typedef uint32_t crc_t;
#define POLYNOMIAL 0xedb88320ul
#else
typedef uint16_t crc_t;
#define POLYNOMIAL 0xa001u
#endif

int main(void) {
    for (unsigned i = 0; i < 256; ++i) samples[i] = i;

    OUTPUT = 0x55aau;
    crc_t crc = (crc_t)-1;
    for (unsigned i = 0; i < 256; ++i) {
        crc ^= samples[i];
        for (unsigned bit = 0; bit < 8; ++bit) {
            uint16_t low = crc & 1u;
            crc >>= 1;
            if (low) crc ^= POLYNOMIAL;
        }
    }
#ifdef CRC32
    crc = ~crc;
    OUTPUT = crc >> 16;
#endif
    OUTPUT = (uint16_t)crc;
    for (;;) {}
}
#endif
