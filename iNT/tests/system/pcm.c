// Optional render-endpoint test. Play 100 ms of quiet stereo PCM, then drain.
#include "../../src/guest/present.h"
extern int printf(const char *, ...), usleep(unsigned);

int main(void) {
    enum { rate = 48000, block = 2400, total = 2 * block };
    static float pcm[2 * block];
    if (iuwp_audio_output(0, 1, rate) >= 0 || iuwp_audio_output(pcm, 1, 0) >= 0 ||
        iuwp_audio_output(pcm, IUWP_AUDIO_MAX_FRAMES + 1, rate) >= 0 ||
        iuwp_audio_output((const float *)(uintptr_t)-4, 1, rate) >= 0 ||
        iuwp_audio_output(0, 0, 1) >= 0) return 1;
    int capacity = iuwp_audio_output(0, 0, rate);
    printf("PCM capacity=%d rate=%d\n", capacity, rate);
    if (capacity < 1) return 2;
    if (iuwp_audio_output(0, 0, 44100) >= 0) return 3;
    for (int i = 0; i < block; ++i) {
        int phase = i % 100;
        float v = ((phase < 50 ? phase : 100 - phase) - 25) * .0004f;
        pcm[2*i] = pcm[2*i+1] = v;
    }
    int sent = 0, shortWrites = 0;
    for (int n = 0; n < 1000 && sent < total; ++n) {
        int offset = sent % block;
        int accepted = iuwp_audio_output(pcm + 2 * offset, block - offset, rate);
        if (accepted < 0 || accepted > block - offset || accepted > capacity) return 4;
        if (accepted < block - offset) ++shortWrites;
        sent += accepted;
        if (!accepted) usleep(2000);
    }
    if (sent != total) return 5;
    for (int n = 0; n < 1000; ++n) {
        int available = iuwp_audio_output(0, 0, rate);
        if (available < 0 || available > capacity) return 6;
        if (available == capacity) {
            // Empty client padding can precede device playback by a period.
            // Keep the stream alive for two buffers and verify its clock in the host test.
            usleep((unsigned)(2000000ull * capacity / rate));
            printf("PCM drained=%d short_writes=%d\n", sent, shortWrites);
            return iuwp_audio_output(0, 0, 0) ? 7 : 0;
        }
        usleep(2000);
    }
    return 8;
}
