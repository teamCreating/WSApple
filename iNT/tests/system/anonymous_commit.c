#include "../guest/calls.h"

// Link like tests/system/arenas.c and run with --sysroot. The host can sample private
// commit during each numbered window. Exercise both anonymous entry points.
static int stage(char value) {
    return output(1, &value, 1) == 1 && call(230, 0, 0, 250, 0, 0, 0) == 0;
}

#define CHECK(x) do { if (!(x)) return __LINE__; } while (0)
int main(void) {
    const word page = 16384, size = 32ul << 20;
    const word task = call(-28, 0, 0, 0, 0, 0, 0);
    CHECK(stage('0'));
    word a = call(197, 0, size, 3, 0x1002, -1, 0), b = 0;
    CHECK((long)a > 0 && !call(-10, task, (word)&b, size, 1, 0, 0));
    CHECK(b && a != b && stage('1'));
    volatile unsigned char *x = (void*)a, *y = (void*)b;
    CHECK(!call(75, a, page, 11, 0, 0, 0));
    CHECK(!call(74, b + page, page, 1, 0, 0, 0));
    CHECK(!y[page] && !call(74, b + page, page, 3, 0, 0, 0));
    word off = 0;
    const word targets[] = {size / 100, size / 4, size};
    for (unsigned i = 0; i < 3; ++i) {
        for (; off < targets[i]; off += page) {
            CHECK(!x[off] && !y[off]);
            x[off] = 1 + (off / page) % 253;
            y[off] = 254 - (off / page) % 253;
        }
        CHECK(stage('2' + i));
    }
    for (off = 0; off < size; off += page)
        CHECK(x[off] == 1 + (off / page) % 253 && y[off] == 254 - (off / page) % 253);
    CHECK(!call(73, a, size, 0, 0, 0, 0) && !call(-12, task, b, size, 0, 0, 0));
    CHECK(stage('5'));
    // A lazy run must not bridge a hole or a fixed replacement.
    a = call(197, 0, size, 3, 0x1002, -1, 0);
    CHECK((long)a > 0 && !call(73, a + page, page, 0, 0, 0, 0));
    CHECK(call(197, a + page, page, 3, 0x1012, -1, 0) == (long)(a + page));
    x = (void*)a;
    x[page] = 7;
    CHECK(!x[0] && !x[2*page] && x[page] == 7);
    CHECK(!call(73, a, size, 0, 0, 0, 0));
    return 0;
}
