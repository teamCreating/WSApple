#include "../guest/calls.h"

// A system process must be able to hold multiple arenas while dyld and
// the frameworks are live. Check both ends without touching every page.
int main(void) {
    const word arena = 128ul << 20;
    word memory = 0, size = sizeof memory;
    if (call(274, (word)"hw.memsize", 10, (word)&memory, (word)&size, 0, 0) ||
        size != sizeof memory || memory <= 2 * arena) return 1;
    if (memory != *(const volatile word *)(0xfffffc000ul + 0x38)) return 2;
    long first = call(197, 0, arena, 3, 0x41002, -1, 0);
    long second = call(197, 0, arena, 3, 0x41002, -1, 0);
    if (first <= 0 || second <= 0 || first == second) return 3;
    volatile char *a = (volatile char *)first, *b = (volatile char *)second;
    a[arena - 1] = 'A';
    b[0] = 'B';
    if (a[0] || b[arena - 1] || b[0] != 'B' || a[arena - 1] != 'A') return 4;
    long third = call(197, 0, 2 * arena + 1, 3, 0x41002, -1, 0);
    if (third <= 0) return 5;
    volatile char *c = (volatile char *)third;
    c[2 * arena] = 'C';
    if (c[0] || c[2 * arena] != 'C' || call(73, third, 2 * arena + 1, 0, 0, 0, 0)) return 7;
    if (call(197, 0, 2 * arena + 1, 3, 0x41012, -1, 0) != -22) return 8;
    if (call(73, first, arena, 0, 0, 0, 0) || b[0] != 'B' ||
        call(73, second, arena, 0, 0, 0, 0)) return 6;
    // WebKit reserves a naturally aligned 2 GiB arena through mach_vm_map.
    unsigned task = call(-28, 0, 0, 0, 0, 0, 0), port = call(-26, 0, 0, 0, 0, 0, 0);
    const unsigned length = 1u << 31;
    unsigned msg[32] = {0x80001513, 100, task, port, 0, 4811, 1, 0, 0, 19u << 16, 0, 1,
                        0, 0, length, 0, length - 1, 0, 0x3f000001, 0, 0, 0, 3, 3, 1};
    if (call(-31, (word)msg, 3, 100, sizeof msg, port, 0) || msg[8]) return 9;
    word base = msg[9] | ((word)msg[10] << 32);
    if (!base || (base & (length - 1))) return 10;
    volatile char *d = (volatile char *)base;
    d[0] = 'X';
    d[length - 1] = 'Y';
    if (d[0] != 'X' || d[length - 1] != 'Y' || call(-12, task, base, length, 0, 0, 0)) return 11;
    return 0;
}
