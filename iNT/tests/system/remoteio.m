// SDK-free iOS RemoteIO output probe. Only request output, never microphone access.
typedef struct { unsigned type, subtype, manufacturer, flags, mask; } Description;
typedef struct { unsigned channels, bytes; void *data; } Buffer;
typedef struct { unsigned count; Buffer buffers[]; } BufferList;
typedef int (*Render)(void *, unsigned *, const void *, unsigned, unsigned, BufferList *);
typedef struct { Render render; void *context; } Callback;
typedef struct {
    double rate;
    unsigned format, flags, packetBytes, packetFrames, frameBytes, channels, bits, reserved;
} Format;
typedef struct {
    double sample;
    unsigned long long host;
    double scalar;
    unsigned long long word;
    unsigned smpte[6], flags, reserved;
} TimeStamp;
extern void *AudioComponentFindNext(void *, const Description *);
extern int AudioComponentInstanceNew(void *, void **), AudioComponentInstanceDispose(void *);
extern int AudioUnitSetProperty(void *, unsigned, unsigned, unsigned, const void *, unsigned);
extern int AudioUnitGetProperty(void *, unsigned, unsigned, unsigned, void *, unsigned *);
extern int AudioUnitInitialize(void *), AudioUnitUninitialize(void *);
extern int AudioOutputUnitStart(void *), AudioOutputUnitStop(void *);
extern int printf(const char *, ...), fflush(void *), usleep(unsigned);
extern void bzero(void *, unsigned long);
extern char *getenv(const char *);
extern int strcmp(const char *, const char *);

static _Atomic unsigned frames;
@interface AVAudioSession
+ (instancetype)sharedInstance;
- (_Bool)setCategory:(id)category withOptions:(unsigned long)options error:(id *)error;
- (_Bool)setPreferredIOBufferDuration:(double)duration error:(id *)error;
- (_Bool)setPreferredSampleRate:(double)rate error:(id *)error;
- (_Bool)setActive:(_Bool)active error:(id *)error;
- (double)preferredIOBufferDuration;
- (double)IOBufferDuration;
- (double)preferredSampleRate;
- (double)sampleRate;
- (unsigned long)categoryOptions;
@end
extern id const AVAudioSessionCategoryAmbient;
static int signal;
static unsigned maxBlock = 512;
static unsigned long long lastHost;
static int render(void *ctx, unsigned *flags, const void *time, unsigned bus, unsigned count, BufferList *list) {
    (void)ctx; (void)time;
    if (bus || !list || !list->count || !count) return -50;
    if (signal) {
        const TimeStamp *stamp = time;
        unsigned offset = frames;
        if (!stamp || (stamp->flags & 3) != 3 || stamp->sample != offset || stamp->host < lastHost ||
            list->count != 1 || list->buffers[0].channels != 2 || list->buffers[0].bytes != count * 4 ||
            !list->buffers[0].data || count > maxBlock) return -50;
        lastHost = stamp->host;
        short *samples = list->buffers[0].data;
        for (unsigned i = 0; i < count; ++i) {
            int phase = (offset + i) % 100;
            short v = ((phase < 50 ? phase : 100 - phase) - 25) * 10;
            samples[2 * i] = samples[2 * i + 1] = v;
        }
        frames += count;
        return 0;
    }
    for (unsigned i = 0; i < list->count; ++i) {
        if (!list->buffers[i].data || !list->buffers[i].bytes) return -50;
        bzero(list->buffers[i].data, list->buffers[i].bytes);
    }
    *flags |= 1u << 4; // kAudioUnitRenderAction_OutputIsSilence
    frames += count;
    return 0;
}

static int report(const char *stage, int status) {
    printf("RemoteIO %s status=%d\n", stage, status);
    fflush(0);
    return status;
}

static int play(unsigned rate, AVAudioSession *session) {
    frames = 0;
    const Description output = {'auou', 'rioc', 'appl', 0, 0};
    void *component = AudioComponentFindNext(0, &output), *unit = 0;
    if (!component) { printf("RemoteIO component missing\n"); return 1; }
    if (report("create", AudioComponentInstanceNew(component, &unit)) || !unit) return 2;
    const Callback callback = {render, 0};
    enum { setRenderCallback = 23, inputScope = 1 };
    int rc = 0;
    if (signal) {
        unsigned limit = 512;
        Format format = {rate, 'lpcm', 4 | 8, 4, 1, 4, 2, 16, 0};
        unsigned bytes = sizeof format;
        if (AudioUnitSetProperty(unit, 8, inputScope, 0, &format, bytes - 1) == 0 ||
            AudioUnitSetProperty(unit, 8, inputScope, 0, &format, bytes) ||
            AudioUnitSetProperty(unit, 14, 0, 0, &limit, sizeof limit)) return 10;
        bzero(&format, bytes);
        if (AudioUnitGetProperty(unit, 8, inputScope, 0, &format, &bytes) || bytes != sizeof format ||
            format.bits != 16 || format.channels != 2 || format.rate != rate) return 11;
    }
    if (report("callback", AudioUnitSetProperty(unit, setRenderCallback, inputScope, 0, &callback, sizeof callback))) rc = 3;
    else if (report("initialize", AudioUnitInitialize(unit))) rc = 4;
    else {
        if (report("start", AudioOutputUnitStart(unit))) rc = 5;
        else {
            // A new preference cannot replace the endpoint owned by this unit.
            if (session && rate == 24000 && (![session setPreferredSampleRate:48000 error:0] ||
                [session preferredSampleRate] != 48000 || [session sampleRate] != rate)) rc = 15;
            unsigned goal = signal ? 9600 : 1;
            for (int i = 0; i < 100 && frames < goal; ++i) usleep(10000);
            if (report("stop", AudioOutputUnitStop(unit))) rc = 6;
            printf("RemoteIO rendered frames=%u\n", (unsigned)frames);
            if (frames < goal && !rc) rc = 7;
        }
        if (report("uninitialize", AudioUnitUninitialize(unit)) && !rc) rc = 8;
    }
    if (report("dispose", AudioComponentInstanceDispose(unit)) && !rc) rc = 9;
    return rc;
}

int main(void) {
    const char *mode = getenv("IUWP_TEST_AUDIO_SIGNAL");
    signal = mode && strcmp(mode, "0");
    if (!mode || strcmp(mode, "switch")) return play(48000, 0);
    @autoreleasepool {
        AVAudioSession *session = [AVAudioSession sharedInstance];
        for (unsigned rate = 24000; rate <= 48000; rate *= 2) {
            maxBlock = rate / 100;
            if (![session setCategory:AVAudioSessionCategoryAmbient withOptions:1 error:0] ||
                !([session categoryOptions] & 1) || ![session setPreferredIOBufferDuration:.01 error:0] ||
                ![session setPreferredSampleRate:rate error:0] || ![session setActive:1 error:0]) return 12;
            if ([session preferredSampleRate] != rate || [session sampleRate] != rate ||
                [session preferredIOBufferDuration] != .01 || !([session IOBufferDuration] > 0 &&
                [session IOBufferDuration] <= .01)) return 13;
            int rc = play(rate, session);
            if (rc) return rc;
            if (![session setActive:0 error:0]) return 14;
        }
    }
    return 0;
}
