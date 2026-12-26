#include "calls.h"

static volatile char zero_fill[32768];

int main(int argc, char **argv) {
    const word page = 16384;
    if (zero_fill[page] || zero_fill[0]) return 1;
    zero_fill[page] = 1;
    if (call(20, 0, 0, 0, 0, 0, 0) <= 0) return 2;
    if (call(9999, 0, 0, 0, 0, 0, 0) != -78) return 3;
    if (output(3, "x", 1) != -9 || output(1, 0, 1) != -14) return 4;
    long base = call(197, 0, page + 1, 3, 0x1002, -1, 0);
    if (base <= 0 || base % page) return 5;
    volatile char *data = (volatile char *)base;
    if (data[2 * page - 1]) return 6;
    data[page - 1] = 'A';
    data[page] = 'B';
    if (output(1, (const char *)base + page - 1, 2) != 2) return 7;
    if (call(74, base + page, 1, 0, 0, 0, 0)) return 8;
    if (output(1, (const char *)base + page - 1, 2) != -14) return 9;
    if (argc > 1 && argv[1][0] == 'p') data[page] = 1;
    if (call(73, base, page * 2, 0, 0, 0, 0)) return 10;
    if (output(1, (const char *)base, 1) != -14) return 11;
    if (argc > 1 && argv[1][0] == 'u') return data[0];
    // Split a contiguous run twice. A two-page request must skip the
    // first hole, then a single page must reuse it. Release across a gap.
    long block = call(197, 0, 8 * page, 3, 0x1002, -1, 0);
    if (block != base) return 14;
    if (call(73, block + page, page, 0, 0, 0, 0) ||
        call(73, block + 4 * page, 2 * page, 0, 0, 0, 0)) return 15;
    if (call(197, 0, 2 * page, 3, 0x1002, -1, 0) != block + 4 * page) return 16;
    if (call(197, 0, page, 3, 0x1002, -1, 0) != block + page) return 18;
    // BSD munmap requires full coverage. Mach deallocation accepts holes.
    long task = call(-28, 0, 0, 0, 0, 0, 0);
    if (call(73, block + 3 * page, page, 0, 0, 0, 0) ||
        call(73, block + page, 6 * page, 0, 0, 0, 0) != -12 ||
        call(-12, task, block + page, 6 * page, 0, 0, 0)) return 19;
    if (call(197, 0, 6 * page, 3, 0x1002, -1, 0) != block + page) return 20;
    if (call(73, block, 8 * page, 0, 0, 0, 0)) return 21;
    if (output(2, "ok\n", 3) != 3) return 12;
    call(1, 17, 0, 0, 0, 0, 0);
    return 13;
}
