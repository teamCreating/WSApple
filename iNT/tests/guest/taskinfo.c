// SPDX-License-Identifier: GPL-3.0-or-later
// Adapt iDroid tests/abi/taskdyld.c to the raw ARM64 MIG wire format.
#include "calls.h"

typedef unsigned u32;
typedef struct { word data, receive; u32 sendSize, receiveSize; } Vector;

static long query(u32 *message, u32 *response, u32 dest, u32 reply, u32 id, u32 size, int vector) {
    message[0] = 19 | (21 << 8);
    message[1] = size;
    message[2] = dest;
    message[3] = reply;
    message[4] = 0;
    message[5] = id;
    message[6] = 0;
    message[7] = 1;
    if (vector) {
        Vector v = {(word)message, (word)response, size, 128};
        return call8(-47, (word)&v, (1ul << 32) | 3, (1ul << 32) | message[0],
                     ((word)reply << 32) | dest, (word)id << 32, (word)reply << 32, 1, 0);
    }
    return call(-31, (word)message, 3, size, 128, reply, 0);
}

int main(void) {
    u32 task = call(-28, 0, 0, 0, 0, 0, 0);
    u32 host = call(-29, 0, 0, 0, 0, 0, 0);
    u32 port = call(-26, 0, 0, 0, 0, 0, 0);
    u32 message[32], separate[32], count = 1;
    if (call(-13, 0, (word)&count, 0, 0, 0, 0) || count) return 1;
    if (query(message, 0, host, port, 202, 24, 0)) return 2;
    if (message[5] != 302 || message[8] || message[9] != 16384 || message[10]) return 3;
    message[8] = 1;
    message[9] = 12;
    if (query(message, separate, host, port, 200, 40, 1)) return 4;
    if (separate[8] || separate[9] != 12 || separate[10] != 1 || separate[13] != 0x100000c) return 5;
    for (u32 cap = 3; cap <= 6; ++cap) {
        int vector = cap & 1;
        u32 *response = vector ? separate : message;
        message[8] = 17;
        message[9] = cap;
        if (query(message, separate, task, port, 3405, 40, vector)) return 6;
        if (response[0] != (18 << 8) || response[2] || response[3] != port ||
            response[5] != 3505 || response[7] != 1) return 7;
        if (response[response[1] / 4 + 1] != 8) return 8;
        u32 result[3] = {response[8], 0, 0};
        if (!response[8]) {
            result[1] = response[9];
            word address = response[10] | ((word)response[11] << 32);
            if (!address || *(volatile u32*)address != 17 || response[12] != 256 || response[13]) return 9;
            if (response[9] >= 5) result[2] = response[14];
        }
        if (output(1, result, sizeof result) != sizeof result) return 10;
    }
    if (query(message, 0, task, port, 3405, 36, 0) || (int)message[8] != -304) return 11;
    if (query(message, 0, task, port, 99000, 24, 0) || (int)message[8] != -303) return 12;
    u32 name = 0, pid = call(20, 0, 0, 0, 0, 0, 0), reported = 0;
    u32 restricted[2];
    restricted[0] = call(-44, task, pid, (word)&name, 0, 0, 0);
    if (restricted[0] || name == task || !name) return 13;
    if (call(-46, name, (word)&reported, 0, 0, 0, 0) || reported != pid) return 14;
    message[8] = 15; // TASK_AUDIT_TOKEN needs all eight words.
    message[9] = 7;
    if (query(message, 0, name, port, 3405, 40, 0) || message[8] != 4) return 23;
    message[8] = 15;
    message[9] = 8;
    if (query(message, 0, name, port, 3405, 40, 0) || message[8] ||
        message[9] != 8 || message[15] != pid) return 24;
    message[8] = 17;
    message[9] = 5;
    if (query(message, 0, name, port, 3405, 40, 0)) return 15;
    restricted[1] = message[8];
    if (call(-18, task, name, 0, 0, 0, 0) || !call(-46, name, (word)&reported, 0, 0, 0, 0)) return 16;
    if (output(1, restricted, sizeof restricted) != sizeof restricted) return 17;
    const u32 setDyldImages = 15;
    u32 relocated[16] = {17};
    word address = (word)relocated;
    if (call(336, setDyldImages, 0, 0, 0, address, sizeof relocated) != -22 ||
        call(336, setDyldImages, pid, 0, 0, 0, sizeof relocated) != -22 ||
        call(336, setDyldImages, pid, 0, 0, ~(word)15, sizeof relocated) != -22) return 19;
    if (call(336, setDyldImages, pid, 0, 0, address, sizeof relocated) ||
        call(336, setDyldImages, pid, 0, 0, address + 4, sizeof relocated) != -22) return 20;
    message[8] = 17;
    message[9] = 5;
    if (query(message, 0, task, port, 3405, 40, 0) || message[8] || message[9] != 5 ||
        (message[10] | ((word)message[11] << 32)) != address ||
        message[12] != sizeof relocated || message[13] || message[14] != 1) return 21;
    // WebContent queries the full 24C69 TASK_VM_INFO with a 424-byte receive.
    for (u32 cap = 38; cap <= 94; cap += 55) {
        u32 vm[106] = {0x1513, 40, task, port, 0, 3405, 0, 1, 22, cap};
        if (call(-31, (word)vm, 3, 40, sizeof vm, port, 0) || vm[8] || vm[9] != cap ||
            vm[1] != 40 + cap * 4 || vm[13] != 16384 || !vm[12]) return 25;
        word size = vm[10] | ((word)vm[11] << 32), rss = vm[14] | ((word)vm[15] << 32);
        word footprint = vm[46] | ((word)vm[47] << 32);
        if (!footprint || footprint > rss || rss > size || rss % 16384) return 26;
        if (cap == 93 && (!vm[51] || !(vm[94] | vm[95]))) return 27;
    }
    // mach_vm_read returns an independent mapping, even for an unaligned source.
    word source = (word)&relocated[1];
    relocated[1] = 123;
    message[8] = source;
    message[9] = source >> 32;
    message[10] = 4;
    message[11] = 0;
    if (query(message, 0, task, port, 4804, 48, 0) || message[1] != 56 ||
        message[6] != 1 || message[10] != 4 || message[13] != 4) return 28;
    word snapshot = message[7] | ((word)message[8] << 32);
    relocated[1] = 456;
    if (!snapshot || *(volatile u32*)snapshot != 123 || call(-12, task, snapshot, 4, 0, 0, 0)) return 29;
    message[8] = message[9] = message[11] = 0;
    message[10] = 4;
    if (query(message, 0, task, port, 4804, 48, 0) || message[8] != 1) return 30;
    if (output(1, "end: reached\n", 13) != 13) return 18;
    return 0;
}
