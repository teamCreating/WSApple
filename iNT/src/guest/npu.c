// SPDX-License-Identifier: GPL-3.0-or-later
#include "npu.h"

extern uint32_t bootstrap_port, mach_task_self_;
extern int bootstrap_look_up(uint32_t, const char*, uint32_t*);
extern uint32_t mach_reply_port(void);
extern int mach_msg(void*, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
extern int mach_port_mod_refs(uint32_t, uint32_t, int, int);
extern int mach_port_deallocate(uint32_t, uint32_t);

typedef struct {
    uint32_t bits, size, remote, local, voucher, id, ndr[2];
} Header;
typedef union {
    struct { Header header; IuwpNpuRequest request; } send;
    struct { Header header; int32_t status; IuwpNpuInfo sizes; } receive;
} Message;
_Static_assert(sizeof(Header) == 32 && sizeof(Message) == 56, "NPU Mach ABI");

static int exchange(Message* message, uint32_t id, IuwpNpuInfo* info) {
    // Retain the service send right for the task. Each call owns a reply port.
    static uint32_t cached;
    uint32_t server = __atomic_load_n(&cached, __ATOMIC_ACQUIRE);
    if (!server) {
        if (!bootstrap_port || !mach_task_self_) return -1;
        int rc = bootstrap_look_up(bootstrap_port, IUWP_NPU_SERVICE, &server);
        if (rc || !server) return rc ? rc : -1;
        uint32_t prior = 0;
        if (!__atomic_compare_exchange_n(&cached, &prior, server, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            mach_port_deallocate(mach_task_self_, server);
            server = prior;
        }
    }
    uint32_t reply = mach_reply_port();
    if (!reply) return -1;
    uint32_t size = info ? sizeof(Header) : sizeof(message->send);
    message->send.header = (Header){19 | (21 << 8), size, server, reply, 0, id, {0, 1}};
    int rc = mach_msg(message, 3, size, sizeof *message, reply, 0, 0);
    if (!rc) {
        const Header* header = &message->receive.header;
        if (header->id != id + 100 || header->remote || header->local != reply ||
            (header->bits & 0x80000000u) || header->ndr[0] || header->ndr[1] != 1 ||
            header->size < 36 || header->size != (info && !message->receive.status ? 44u : 36u))
            rc = -1;
        else if ((rc = message->receive.status) == 0 && info)
            *info = message->receive.sizes;
    }
    int release = mach_port_mod_refs(mach_task_self_, reply, 1, -1);
    return rc ? rc : release;
}

int iuwp_npu_info(IuwpNpuInfo* sizes) {
    return iuwp_npu_model_info(0, sizes);
}

int iuwp_npu_model_info(uint16_t slot, IuwpNpuInfo* sizes) {
    Message message;
    return sizes ? exchange(&message, ((uint32_t)slot << 16) | IUWP_NPU_INFO, sizes) : -1;
}

int iuwp_npu_infer(const float* input, float* output, IuwpNpuInfo sizes) {
    return iuwp_npu_model_infer(0, input, output, sizes);
}

int iuwp_npu_model_infer(uint16_t slot, const float* input, float* output, IuwpNpuInfo sizes) {
    Message message;
    message.send.request = (IuwpNpuRequest){(uintptr_t)input, (uintptr_t)output, sizes};
    return exchange(&message, ((uint32_t)slot << 16) | IUWP_NPU_INFER, 0);
}
