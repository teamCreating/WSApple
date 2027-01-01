// SPDX-License-Identifier: GPL-3.0-only
#include "calls.h"

#define CHECK(x) do { if (!(x)) { call(1, __LINE__, 0, 0, 0, 0, 0); __builtin_trap(); } } while (0)
static unsigned task, handler, tid, mode;
static word page;

static void policies(unsigned thread, unsigned reply) {
    unsigned fifo[16] = {0x1513, 48, thread, reply, 0, 3616, 0, 1, 4, 1, 45, 1};
    CHECK(!call(-31, (word)fifo, 3, 48, sizeof fifo, reply, 0) && !fifo[8]);
    for (unsigned i = 0; i < 3; ++i) {
        unsigned get[16] = {0x1513, 44, thread, reply, 0, 3618, 0, 1, 1, 1, i == 1};
        CHECK(!call(-31, (word)get, 3, 44, sizeof get, reply, 0));
        CHECK(!get[8] && get[9] == 1 && get[10] == (i != 0) && get[11] == (i == 1));
        if (i == 1) {
            unsigned set[16] = {0x1513, 44, thread, reply, 0, 3617, 0, 1, 1, 1, 1};
            CHECK(!call(-31, (word)set, 3, 44, sizeof set, reply, 0) && !set[8]);
        }
    }
    unsigned normal[16] = {0x1513, 48, thread, reply, 0, 3616, 0, 1, 1, 1, 31, 0};
    CHECK(!call(-31, (word)normal, 3, 48, sizeof normal, reply, 0) && !normal[8]);
    unsigned invalid[16] = {0x1513, 48, thread, reply, 0, 3616, 0, 1, 1, 1, 128, 0};
    CHECK(!call(-31, (word)invalid, 3, 48, sizeof invalid, reply, 0) && invalid[8] == 4);
}

static int install(unsigned thread, unsigned reply, unsigned port, unsigned mask, unsigned behavior, unsigned flavor) {
    unsigned req[15] = {0x80001513, 60, thread, reply, 0, 3613, 1, port, 0, 19u << 16, 0, 1, mask, behavior, flavor};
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

static int stateMode(void) { return mode == 'u' || mode == 'f' || mode == 'b'; }

static void stateServer(unsigned *msg) {
    unsigned unified = mode != 'f';
    unsigned count = unified ? 70 : 68, flavor = unified ? 1 : 6;
    CHECK(msg[0] == 0x1112 && msg[1] == (16 + count) * 4 && msg[2] && msg[3] == handler && msg[5] == 2406);
    CHECK(msg[7] == 1 && msg[8] == 1 && msg[9] == 2 && msg[10] == 2 && !msg[11]);
    CHECK((msg[12] | ((word)msg[13] << 32)) == page + 8);
    CHECK(msg[14] == flavor && msg[15] == count);
    if (unified) CHECK(msg[16] == 6 && msg[17] == 68);
    unsigned response[81] = {18, (11 + count) * 4, msg[2], 0, 0, 2506, 0, 1, 0, flavor, count};
    for (unsigned i = 0; i < count; ++i) response[11 + i] = msg[16 + i];
    unsigned *state = response + 11 + (unified ? 2 : 0);
    // Skip the protected STR and return a marker in x9.
    state[64] += 4;
    state[18] = 0x12345678;
    state[19] = 0;
    if (mode == 'b') response[10] = count + 1;
    CHECK(!call(-31, (word)response, 1, response[1], 0, 0, 0));
}

static void server(void) {
    unsigned self = call(-27, 0, 0, 0, 0, 0, 0), reply = call(-26, 0, 0, 0, 0, 0, 0);
    query(self, reply, 0);
    unsigned msg[128];
    if (mode == 's') {
        // Without MACH_RCV_LARGE an undersized receive discards the
        // request. The faulting thread must not stay blocked indefinitely.
        call(-31, (word)msg, 2, 0, 48, handler, 0);
        __builtin_trap();
    }
    CHECK(!call(-31, (word)msg, 2, 0, sizeof msg, handler, 0));
    if (stateMode()) {
        stateServer(msg);
        call(361, 0, 0, self, 0, 0, 0);
        __builtin_trap();
    }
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
    policies(self, reply);
    CHECK(!call(-16, task, 1, (word)&handler, 0, 0, 0));
    CHECK(install(self, reply, handler, 0x22, 0x80000004, 7) == 17);
    CHECK(!call(-21, task, handler, handler, 20, 0, 0));
    CHECK(install(self, reply, handler, 1, 0x80000004, 7) == 4);
    CHECK(install(self, reply, handler, 2, 1, 7) == 46);
    // EXC_BAD_ACCESS and EXC_SOFTWARE with MACH_EXCEPTION_CODES and
    // EXCEPTION_IDENTITY_PROTECTED. Preserve the action after deallocation.
    CHECK(!install(self, reply, handler, 0x22, 0x80000004, 7));
    // WebKit can install EXCEPTION_STATE with no enabled exception bits.
    CHECK(!install(self, reply, handler, 0, 0x80000002, 1));
    query(self, reply, 0x22);
    if (stateMode()) {
        unsigned flavor = mode == 'f' ? 6 : 1;
        CHECK(!install(self, reply, handler, 2, 0x80000002, flavor));
        unsigned get[128] = {0x1513, 36, self, reply, 0, 3614, 0, 1, 0x22};
        CHECK(!call(-31, (word)get, 3, 36, sizeof get, reply, 0));
        CHECK(get[105] == 2 && get[7] == handler && get[10] == handler);
        CHECK(get[106] == 2 && get[107] == 0x20 && get[108] == 0x80000002 && get[109] == 0x80000004);
        CHECK(get[110] == flavor && get[111] == 7);
        for (int i = 0; i < 2; ++i) CHECK(!call(-18, task, handler, 0, 0, 0, 0));
    }
    CHECK(!call(-18, task, handler, 0, 0, 0, 0));
    CHECK(!install(self, reply, 0, 0x20, 0, 7));
    if (!stateMode()) query(self, reply, 2);
    CHECK(!call(-10, task, (word)&page, 16384, 1, 0, 0));
    CHECK(!call(-14, task, page, 16384, 0, 1, 0));
    CHECK((word)call(360, (word)server, 0, (word)(stack + sizeof stack), (word)thread, 0x01000000, 0) == (word)thread);
    if (stateMode()) {
        word marker;
        __asm__ volatile("mov x9, #0\n str xzr, [%1]\n mov %0, x9"
                         : "=r"(marker) : "r"(page + 8) : "x9", "memory");
        CHECK(marker == 0x12345678 && mode != 'b');
    } else {
        *(volatile word *)(page + 8) = 0x12345678;
        CHECK(*(volatile word *)(page + 8) == 0x12345678);
    }
    CHECK(!install(self, reply, 0, 2, 0, 7));
    query(self, reply, 0);
    return 0;
}
