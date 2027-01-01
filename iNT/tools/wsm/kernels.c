// SPDX-License-Identifier: GPL-3.0-only
// Freestanding A64 guest. Check results before emitting raw counter deltas.
#include "../../tests/guest/calls.h"

static word ticks(void) {
    word t;
    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(t) :: "memory");
    return t;
}

// Same guest PC and instruction sequence for the writable global, constant and stack.
static const word constant = 7;
static volatile word writable;

__attribute__((noinline)) static word loads(const volatile word *base, word n) {
    word result = 0;
    __asm__ volatile("1: ldr x9, [%2]\n add %0, %0, x9\n subs %1, %1, #1\n b.ne 1b"
                     : "+&r"(result), "+&r"(n) : "r"(base) : "x9", "memory", "cc");
    return result;
}

__attribute__((noinline)) static word integer(word n) {
    word result = 0;
    __asm__ volatile("1: add %0, %0, %1\n subs %1, %1, #1\n b.ne 1b"
                     : "+&r"(result), "+r"(n) :: "cc");
    return result;
}

__attribute__((noinline)) static word indirect(word n) {
    word result = 0;
    __asm__ volatile("adr x9, 2f\n 1: blr x9\n subs %1, %1, #1\n b.ne 1b\n b 3f\n"
                     "2: add %0, %0, %1\n ret\n 3:"
                     : "+&r"(result), "+r"(n) :: "x9", "x30", "cc");
    return result;
}

// First traversal includes translation. All branches stay inside the fixture.
__attribute__((noinline)) static word blocks(word seed) {
    __asm__ volatile(".rept 4096\n add %0, %0, #1\n b 1f\n 1:\n .endr"
                     : "+r"(seed));
    return seed;
}

typedef unsigned lanes __attribute__((vector_size(16)));

__attribute__((noinline)) static lanes fused(word n, word flags) {
    lanes result;
    __asm__ volatile("msr fpsr, %2\n movi v0.4s, #0\n fmov v1.4s, #0.5\n"
                     "1: fmla v0.4s, v1.4s, v1.4s\n subs %1, %1, #1\n b.ne 1b\n"
                     "mov %0.16b, v0.16b"
                     : "=w"(result), "+&r"(n) : "r"(flags) : "v0", "v1", "cc");
    return result;
}

__attribute__((noinline)) static lanes widening(word n) {
    lanes result;
    __asm__ volatile("movi v0.4s, #0\n movi v1.16b, #3\n movi v2.8h, #5\n"
                     "1: uxtl v3.8h, v1.8b\n umlal v0.4s, v3.4h, v2.4h\n"
                     "subs %1, %1, #1\n b.ne 1b\n mov %0.16b, v0.16b"
                     : "=w"(result), "+r"(n) :: "v0", "v1", "v2", "v3", "cc");
    return result;
}

static int equal(lanes v, unsigned x) {
    return v[0] == x && v[1] == x && v[2] == x && v[3] == x;
}

int main(void) {
    const word n = 2000000, sum = n * (n + 1) / 2;
    word frequency;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(frequency));
    if (!frequency || output(1, &frequency, sizeof frequency) != sizeof frequency) return 1;
    volatile word local = constant;
    writable = constant;
    word start = ticks();
    word first = blocks(n);
    word middle = ticks();
    word second = blocks(n);
    word end = ticks();
    word times[] = {middle - start, end - middle};
    if (first != n + 4096 || second != first || output(1, times, sizeof times) != sizeof times) return 7;
    for (int round = 0; round < 2; ++round) {
        word t[10], flags;
        t[0] = ticks();
        word a = integer(n);
        t[1] = ticks();
        word b = indirect(n);
        t[2] = ticks();
        word c = loads(&writable, n);
        t[3] = ticks();
        word d = loads(&constant, n);
        t[4] = ticks();
        word stack = loads(&local, n);
        t[5] = ticks();
        lanes e = widening(n);
        t[6] = ticks();
        lanes f = fused(n, 0);
        __asm__ volatile("mrs %0, fpsr" : "=r"(flags));
        if (flags) return 2;
        t[7] = ticks();
        lanes g = fused(n, 16); // FPSR.IXC already set
        __asm__ volatile("mrs %0, fpsr" : "=r"(flags));
        if (flags != 16) return 3;
        t[8] = ticks();
        long pid = call(20, 0, 0, 0, 0, 0, 0);
        for (int i = 1; i < 100000; ++i)
            if (call(20, 0, 0, 0, 0, 0, 0) != pid) return 4;
        t[9] = ticks();
        union { float value; unsigned bits; } expected = { .value = (float)n / 4 };
        if (a != sum || b != sum || c != constant * n || c != d || stack != c || pid <= 0 ||
            !equal(e, 15 * n) || !equal(f, expected.bits) || !equal(g, expected.bits)) return 5;
        if (round) {
            for (int i = 0; i < 9; ++i) t[i] = t[i + 1] - t[i];
            if (output(1, t, 9 * sizeof(word)) != 9 * sizeof(word)) return 6;
        }
    }
    return 0;
}
