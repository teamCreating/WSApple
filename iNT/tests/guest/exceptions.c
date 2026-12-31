// SPDX-License-Identifier: GPL-3.0-only
#include "calls.h"

#define CHECK(x) do { if (!(x)) { call(1, __LINE__, 0, 0, 0, 0, 0); __builtin_trap(); } } while (0)
static unsigned task, handler, tid, mode;
static word page;

static int install(unsigned thread, unsigned reply, unsigned port, unsigned mask, unsigned behavior) {
    unsigned req[15] = {0x80001513, 60, thread, reply, 0, 3613, 1, port, 0, 19u << 16, 0, 1, mask, behavior, 7};
    CHECK(!call(-31, (word)req, 3, 60, sizeof req, reply, 0));
    CHECK(req[5] == 3713 && req[1] == 36);
    return req[8];
}

static void query(unsigned thread, unsigned reply, unsigned expected) {
    unsigned req[128] = {0x1513, 36, thread, reply, 0, 3614, 0, 1, 0x22};
    CHECK(!call(-31, (word)req, 3, 36, sizeof req, reply, 0));
    CHECK(req[5] == 3714 && req[6] == 32 && req[104] == 1);
    CHECK(req[105] == !!expected && req[1] == (expected ? 436 : 424));
    if (expected) {
        CHECK(req[7] == handler && req[106] == expected && req[107] == 0x80000004 && req[108] == 7);
        CHECK(!call(-18, task, handler, 0, 0, 0, 0));
    }
}

static void server(void) {
    unsigned self = call(-27, 0, 0, 0, 0, 0, 0), reply = call(-26, 0, 0, 0, 0, 0, 0);
    query(self, reply, 0);
    unsigned msg[64];
    if (mode == 's') {
        // Without MACH_RCV_LARGE an undersized receive discards the
        // request. The faulting thread must not stay blocked indefinitely.
        call(-31, (word)msg, 2, 0, 48, handler, 0);
        __builtin_trap();
    }
    CHECK(!call(-31, (word)msg, 2, 0, sizeof msg, handler, 0));
    CHECK(msg[0] == 0x80001112 && msg[1] == 80 && msg[2] && msg[3] == handler && msg[5] == 2408);
    CHECK(msg[6] == 1 && msg[7] && msg[7] != task && msg[9] == 17u << 16 && msg[11] == 1);
    CHECK(msg[12] == tid && !msg[13] && msg[14] == 1 && msg[15] == 2 && msg[16] == 2 && !msg[17]);
    CHECK((msg[18] | ((word)msg[19] << 32)) == page + 8);
    unsigned token[32] = {0x1513, 36, msg[7], reply, 0, 3458, 0, 1, 0};
    CHECK(!call(-31, (word)token, 3, 36, sizeof token, reply, 0));
    CHECK(token[5] == 3558 && token[6] == 1 && token[7] == task);
    CHECK(!call(-18, task, msg[7], 0, 0, 0, 0));
    CHECK(!call(-18, task, task, 0, 0, 0, 0));
    if (mode == 'd') {
        CHECK(!call(-18, task, msg[2], 0, 0, 0, 0));
    } else {
        unsigned response[9] = {18, 36, msg[2], 0, 0, 2508, 0, 1, mode == 'r' ? 5 : 0};
        if (!mode) CHECK(!call(-14, task, page, 16384, 0, 3, 0));
        CHECK(!call(-31, (word)response, 1, 36, 0, 0, 0));
    }
    call(361, 0, 0, self, 0, 0, 0);
    __builtin_trap();
}

int main(int argc, char **argv) {
    static word registration[7] = {56, 0, 0, 64, 16};
    static _Alignas(16) char stack[65536], thread[16384];
    mode = argc > 1 ? argv[1][0] : 0;
    CHECK(call(366, (word)server, (word)server, 16384, (word)registration, 56, 0) >= 0);
    task = call(-28, 0, 0, 0, 0, 0, 0);
    tid = call(372, 0, 0, 0, 0, 0, 0);
    unsigned self = call(-27, 0, 0, 0, 0, 0, 0), reply = call(-26, 0, 0, 0, 0, 0, 0);
    CHECK(!call(-16, task, 1, (word)&handler, 0, 0, 0));
    CHECK(install(self, reply, handler, 0x22, 0x80000004) == 17);
    CHECK(!call(-21, task, handler, handler, 20, 0, 0));
    CHECK(install(self, reply, handler, 1, 0x80000004) == 4);
    CHECK(install(self, reply, handler, 2, 1) == 46);
    // EXC_BAD_ACCESS and EXC_SOFTWARE with MACH_EXCEPTION_CODES and
    // EXCEPTION_IDENTITY_PROTECTED. Preserve the action after deallocation.
    CHECK(!install(self, reply, handler, 0x22, 0x80000004));
    CHECK(!call(-18, task, handler, 0, 0, 0, 0));
    query(self, reply, 0x22);
    CHECK(!install(self, reply, 0, 0x20, 0));
    query(self, reply, 2);
    CHECK(!call(-10, task, (word)&page, 16384, 1, 0, 0));
    CHECK(!call(-14, task, page, 16384, 0, 1, 0));
    CHECK((word)call(360, (word)server, 0, (word)(stack + sizeof stack), (word)thread, 0x01000000, 0) == (word)thread);
    *(volatile word *)(page + 8) = 0x12345678;
    CHECK(*(volatile word *)(page + 8) == 0x12345678);
    CHECK(!install(self, reply, 0, 2, 0));
    query(self, reply, 0);
    return 0;
}
