// A render pass submitted from the ARM64 application presentation client.
#include "../../src/guest/present.h"

int main(void) {
    enum { width = 321, height = 241, pixels = width * height };
    static uint32_t frame[pixels + 1];
    const IuwpClearColor blue = {0, 0, 1, 1}, mixed = {.2, .4, .6, 1};
    frame[0] = frame[pixels] = 0xabcdef12;
    if (!iuwp_gpu_clear(frame, UINT32_MAX, 1, blue) ||
        !iuwp_gpu_clear(frame, 8192, 8192, blue) ||
        !iuwp_gpu_clear(frame, 0, 1, blue) ||
        !iuwp_gpu_clear(frame, 1, 1, (IuwpClearColor){.alpha = __builtin_nan("")}) ||
        !iuwp_gpu_clear((void *)(uintptr_t)-2, 1, 1, blue) ||
        !iuwp_gpu_clear((void *)(uintptr_t)1, 1, 1, blue) || frame[0] != 0xabcdef12) return 1;
    if (iuwp_gpu_clear(frame, width, height, blue)) return 2;
    for (unsigned i = 0; i < pixels; ++i) if (frame[i] != 0xff0000ff) return 3;
    if (iuwp_gpu_clear(frame, width, height, mixed)) return 4;
    for (unsigned i = 0; i < pixels; ++i) if (frame[i] != 0xff336699) return 5;
    if (frame[pixels] != 0xabcdef12) return 6;
    return iuwp_submit_frame(frame, width, height, width * 4) ? 7 : 0;
}
