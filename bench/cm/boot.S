# The simulation supplies a zero-filled RAM image including .bss.
# Place the stack just above the last byte of the 64 KiB RV32 memory.
.section .text.entry, "ax"
.globl _start
_start:
    li sp, 65536
    call main
    li t0, 0x80000008
    sw a0, 0(t0)
idle:
    j idle
