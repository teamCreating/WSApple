// SPDX-License-Identifier: GPL-3.0-or-later
#include "../src/guest/npu.h"

#ifdef FREESTANDING
// Exercise the same client without a firmware image. Supply libSystem's Mach
// wrappers using Darwin traps and one inline XPC name lookup.
#include "guest/calls.h"
uint32_t bootstrap_port, mach_task_self_;
uint32_t mach_reply_port(void) { return call(-26, 0, 0, 0, 0, 0, 0); }
int mach_port_mod_refs(uint32_t task, uint32_t name, int right, int delta) {
    return call(-19, task, name, right, delta, 0, 0);
}
int mach_port_deallocate(uint32_t task, uint32_t name) { return call(-18, task, name, 0, 0, 0, 0); }
int mach_msg(void* m, uint32_t flags, uint32_t size, uint32_t capacity,
             uint32_t reply, uint32_t timeout, uint32_t notify) {
    return call8(-31, (word)m, flags, size, capacity, reply, timeout, notify, 0);
}
int bootstrap_look_up(uint32_t bootstrap, const char* key, uint32_t* server) {
    uint32_t reply = mach_reply_port();
    uint32_t size = 60 + ((sizeof(IUWP_NPU_SERVICE) + 3) & ~3u);
    uint32_t msg[64] = {0x1513, size, bootstrap, reply, 0, 0x40000324,
        0x40585043, 5, 0xf000, size - 40, 1, 0x656d616e, 0, 0x9000, sizeof(IUWP_NPU_SERVICE)};
    for (unsigned i = 0; i < sizeof(IUWP_NPU_SERVICE); ++i) ((char*)&msg[15])[i] = key[i];
    int rc = mach_msg(msg, 3, size, sizeof msg, reply, 0, 0);
    if (mach_port_mod_refs(mach_task_self_, reply, 1, -1) || rc || msg[5] != 0x20000000) return -1;
    if (!(msg[0] & 0x80000000u)) return 124;
    if (msg[6] != 1 || msg[9] != (17u << 16)) return -1;
    *server = msg[7];
    return 0;
}
static int startup(void) {
    mach_task_self_ = call(-28, 0, 0, 0, 0, 0, 0);
    uint32_t reply = mach_reply_port();
    uint32_t msg[16] = {0x1513, 36, mach_task_self_, reply, 0, 3409, 0, 1, 4};
    if (mach_msg(msg, 3, 36, sizeof msg, reply, 0, 0) || msg[5] != 3509 || !msg[7]) return 1;
    bootstrap_port = msg[7];
    return mach_port_mod_refs(mach_task_self_, reply, 1, -1);
}
#endif

int main(int argc, char** argv) {
    (void)argv;
#ifdef FREESTANDING
    if (startup()) return 1;
#endif
    IuwpNpuInfo sizes;
    int rc = iuwp_npu_info(&sizes);
    if (argc == 2) return rc == 124 ? 0 : 2;
    float input[16], result[8];
    if (rc || sizes.inputBytes != sizeof input || sizes.outputBytes != sizeof result) return 3;
    for (unsigned i = 0; i < 16; ++i) input[i] = (float)i;
    result[0] = -1;
    if (iuwp_npu_infer(input, result, (IuwpNpuInfo){sizeof input - 4, sizeof result}) != 4 ||
        iuwp_npu_infer(input, result, (IuwpNpuInfo){sizeof input, sizeof result + 4}) != 4) return 4;
    if (iuwp_npu_infer((const float*)1, result, sizes) != 1 ||
        iuwp_npu_infer(input, (float*)-1, sizes) != 1 || result[0] != -1) return 5;
    if (iuwp_npu_infer(input, result, sizes)) return 6;
    for (unsigned j = 0; j < 8; ++j) {
        float expected = 0;
        for (unsigned i = 0; i < 16; ++i) expected += input[i] * (8 * i + j) / 16;
        if (result[j] != expected) return 7;
    }
    // Reuse the compiled request with different data and overlapping buffers.
    for (unsigned i = 0; i < 16; ++i) input[i] = -input[i];
    if (iuwp_npu_infer(input, input, sizes)) return 8;
    for (unsigned j = 0; j < 8; ++j) if (input[j] != 0) return 9;
    return 0;
}
