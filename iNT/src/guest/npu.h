// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>

// Process-local Mach service. Both buffers contain contiguous float32 values
// in the model's port order. Lengths are in bytes, including in the info reply.
#define IUWP_NPU_SERVICE "org.iuwp.npu"
enum { IUWP_NPU_INFO = 1, IUWP_NPU_INFER = 2 };
typedef struct {
    uint32_t inputBytes, outputBytes;
} IuwpNpuInfo;
typedef struct {
    uint64_t input, output;
    IuwpNpuInfo sizes;
} IuwpNpuRequest;

#ifdef __cplusplus
extern "C" {
#endif
int iuwp_npu_info(IuwpNpuInfo* sizes);
int iuwp_npu_infer(const float* input, float* output, IuwpNpuInfo sizes);
int iuwp_npu_model_info(uint16_t slot, IuwpNpuInfo* sizes);
int iuwp_npu_model_infer(uint16_t slot, const float* input, float* output, IuwpNpuInfo sizes);
#ifdef __cplusplus
}
#endif
