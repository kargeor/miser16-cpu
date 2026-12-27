// Every test is a program that counts failures: main returns 0 when all checks pass.
#pragma once
static int failures;
static void check(int ok) { if (!ok) failures++; }
#define UART (*(volatile unsigned *)0xC001)
