// SDK-free iOS RemoteIO output probe. Only request output, never microphone access.
typedef struct { unsigned type, subtype, manufacturer, flags, mask; } Description;
typedef struct { unsigned channels, bytes; void *data; } Buffer;
typedef struct { unsigned count; Buffer buffers[]; } BufferList;
typedef int (*Render)(void *, unsigned *, const void *, unsigned, unsigned, BufferList *);
typedef struct { Render render; void *context; } Callback;
extern void *AudioComponentFindNext(void *, const Description *);
extern int AudioComponentInstanceNew(void *, void **), AudioComponentInstanceDispose(void *);
extern int AudioUnitSetProperty(void *, unsigned, unsigned, unsigned, const void *, unsigned);
extern int AudioUnitInitialize(void *), AudioUnitUninitialize(void *);
extern int AudioOutputUnitStart(void *), AudioOutputUnitStop(void *);
extern int printf(const char *, ...), fflush(void *), usleep(unsigned);
extern void bzero(void *, unsigned long);

static _Atomic unsigned frames;
static int render(void *ctx, unsigned *flags, const void *time, unsigned bus, unsigned count, BufferList *list) {
    (void)ctx; (void)time;
    if (bus || !list || !list->count || !count) return -50;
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

int main(void) {
    const Description output = {'auou', 'rioc', 'appl', 0, 0};
    void *component = AudioComponentFindNext(0, &output), *unit = 0;
    if (!component) { printf("RemoteIO component missing\n"); return 1; }
    if (report("create", AudioComponentInstanceNew(component, &unit)) || !unit) return 2;
    const Callback callback = {render, 0};
    enum { setRenderCallback = 23, inputScope = 1 };
    int rc = 0;
    if (report("callback", AudioUnitSetProperty(unit, setRenderCallback, inputScope, 0, &callback, sizeof callback))) rc = 3;
    else if (report("initialize", AudioUnitInitialize(unit))) rc = 4;
    else {
        if (report("start", AudioOutputUnitStart(unit))) rc = 5;
        else {
            for (int i = 0; i < 100 && !frames; ++i) usleep(10000);
            if (report("stop", AudioOutputUnitStop(unit))) rc = 6;
            printf("RemoteIO rendered frames=%u\n", (unsigned)frames);
            if (!frames && !rc) rc = 7;
        }
        if (report("uninitialize", AudioUnitUninitialize(unit)) && !rc) rc = 8;
    }
    if (report("dispose", AudioComponentInstanceDispose(unit)) && !rc) rc = 9;
    return rc;
}
