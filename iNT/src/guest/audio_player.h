// SPDX-License-Identifier: GPL-3.0-or-later
// Short in-memory AVAudioPlayer clips when the system AudioQueue is unavailable.
// AudioToolbox owns codec selection. Use the same exclusive endpoint as RemoteIO.
extern int AudioFileOpenWithCallbacks(void *, int (*)(void *, int64_t, unsigned, void *, unsigned *),
                                      void *, int64_t (*)(void *), void *, unsigned, void **);
extern int AudioFileClose(void *);
extern int ExtAudioFileWrapAudioFileID(void *, unsigned char, void **);
extern int ExtAudioFileGetProperty(void *, unsigned, unsigned *, void *);
extern int ExtAudioFileSetProperty(void *, unsigned, unsigned, const void *);
extern int ExtAudioFileRead(void *, unsigned *, BufferList *);
extern int ExtAudioFileDispose(void *);
extern void *dispatch_get_global_queue(long, unsigned long);
extern char _dispatch_main_q;
extern void dispatch_async(void *, void (^)(void));
extern id objc_getAssociatedObject(id, const void *);
extern void objc_setAssociatedObject(id, const void *, id, unsigned long);

@interface ClipData
+ (id)dataWithLength:(unsigned long)length;
- (unsigned long)length;
- (const void *)bytes;
- (void *)mutableBytes;
- (void)setLength:(unsigned long)length;
@end
@interface ClipPlayer
- (ClipData *)data;
- (double)duration;
- (double)currentTime;
- (void)setCurrentTime:(double)value;
- (float)volume;
- (long)numberOfLoops;
- (id)delegate;
- (_Bool)respondsToSelector:(SEL)selector;
- (void)audioPlayerDidFinishPlaying:(id)player successfully:(_Bool)ok;
@end

typedef struct { const unsigned char *bytes; int64_t length; } ClipSource;
static int64_t clipSize(void *context) { return ((ClipSource *)context)->length; }
static int clipRead(void *context, int64_t offset, unsigned size, void *bytes, unsigned *read) {
    ClipSource *source = context;
    *read = 0;
    if (offset < 0) return paramErr;
    if (offset >= source->length) return 0;
    if (size > source->length - offset) size = (unsigned)(source->length - offset);
    memcpy(bytes, source->bytes + offset, size);
    *read = size;
    return 0;
}

typedef struct { unsigned rate, count; float samples[]; } Clip;
static char clipKey;
static ClipData *decodeClip(ClipPlayer *player) {
    ClipData *cached = objc_getAssociatedObject(player, &clipKey);
    if (cached) return cached;
    double seconds = [player duration];
    if (!(seconds > 0 && seconds <= 30) || [player numberOfLoops]) return 0;
    ClipData *data = [player data];
    if (![data length] || [data length] > (16u << 20)) return 0;
    ClipSource source = {[data bytes], (int64_t)[data length]};
    void *file = 0, *decoder = 0;
    int rc = AudioFileOpenWithCallbacks(&source, clipRead, 0, clipSize, 0, 0, &file);
    if (!rc) rc = ExtAudioFileWrapAudioFileID(file, 0, &decoder);
    Format inputFormat = {0};
    unsigned size = sizeof inputFormat;
    if (!rc) rc = ExtAudioFileGetProperty(decoder, 'ffmt', &size, &inputFormat);
    double hz = inputFormat.rate;
    if (!rc && (!(hz >= 8000 && hz <= 96000) || (unsigned)hz != hz ||
                !inputFormat.channels || inputFormat.channels > 2)) rc = formatUnsupported;
    if (!rc) {
        Format pcm = {hz, 'lpcm', floatPCM | packed, 8, 1, 8, 2, 32, 0};
        rc = ExtAudioFileSetProperty(decoder, 'cfmt', sizeof pcm, &pcm);
    }
    if (!rc) {
        // Allow codec priming and padding. Never play a truncated clip.
        unsigned limit = (unsigned)(seconds * hz) + 8192;
        cached = [objc_getClass("NSMutableData") dataWithLength:sizeof(Clip) + limit * 8];
        Clip *clip = [cached mutableBytes];
        if (!clip) rc = failedInit;
        while (!rc) {
            unsigned frames = limit - clip->count;
            if (!frames) { rc = formatUnsupported; break; }
            BufferList list = {1, {{2, frames * 8, clip->samples + 2 * clip->count}}};
            rc = ExtAudioFileRead(decoder, &frames, &list);
            if (rc || !frames) break;
            if (frames > limit - clip->count) { rc = formatUnsupported; break; }
            clip->count += frames;
        }
        if (!rc && clip->count) {
            clip->rate = (unsigned)hz;
            [cached setLength:sizeof(Clip) + clip->count * 8];
            objc_setAssociatedObject(player, &clipKey, cached, 1);
        } else cached = 0;
    }
    if (decoder) ExtAudioFileDispose(decoder);
    if (file) AudioFileClose(file);
    LOG("clip decode rate=%.0f bytes=%lu status=%d\n", hz, [cached length], rc);
    return cached;
}

static _Bool (*nativePlay)(id, SEL), (*nativePrepare)(id, SEL), (*nativePlaying)(id, SEL);
static void (*nativeStop)(id, SEL), (*nativePause)(id, SEL);
static unsigned clipPosition;
static unsigned long clipGeneration;
static _Bool prepareClip(id player, SEL cmd) {
    return nativePrepare(player, cmd) || decodeClip(player) != 0;
}
static _Bool isPlayingClip(id player, SEL cmd) {
    os_unfair_lock_lock(&sessionLock);
    _Bool active = owner == player;
    os_unfair_lock_unlock(&sessionLock);
    return active || nativePlaying(player, cmd);
}
static void cancelClip(id player, SEL cmd) {
    double pausedAt = -1;
    os_unfair_lock_lock(&sessionLock);
    if (owner == player) {
        if (cmd == @selector(pause)) pausedAt = (double)clipPosition / sessionRate;
        ++clipGeneration;
        owner = 0;
        releaseEndpoint();
    }
    os_unfair_lock_unlock(&sessionLock);
    (cmd == @selector(stop) ? nativeStop : nativePause)(player, cmd);
    if (pausedAt >= 0) [player setCurrentTime:pausedAt];
}
static _Bool playClip(ClipPlayer *player, SEL cmd) {
    if (nativePlay(player, cmd)) return 1;
    ClipData *data = decodeClip(player);
    const Clip *clip = [data bytes];
    if (!clip || [player numberOfLoops]) return 0;
    double start = [player currentTime] * clip->rate;
    unsigned offset = start > 0 && start < clip->count ? (unsigned)start : 0;
    float gain = [player volume];
    os_unfair_lock_lock(&sessionLock);
    if (owner || !openEndpoint(clip->rate)) {
        _Bool already = owner == player;
        os_unfair_lock_unlock(&sessionLock);
        return already;
    }
    owner = player;
    clipPosition = offset;
    unsigned long ticket = ++clipGeneration;
    os_unfair_lock_unlock(&sessionLock);
    dispatch_async(dispatch_get_global_queue(0, 0), ^{
        const Clip *pcm = [data bytes];
        unsigned at = offset, nonzero = 0, stalled = 0;
        float stereo[2 * IUWP_AUDIO_MAX_FRAMES];
        _Bool ok = 1;
        for (;;) {
            unsigned n = pcm->count - at;
            if (n > IUWP_AUDIO_MAX_FRAMES) n = IUWP_AUDIO_MAX_FRAMES;
            const float *samples = pcm->samples + 2 * at;
            if (gain != 1) {
                for (unsigned i = 0; i < 2 * n; ++i) stereo[i] = samples[i] * gain;
                samples = stereo;
            }
            os_unfair_lock_lock(&sessionLock);
            if (ticket != clipGeneration) { os_unfair_lock_unlock(&sessionLock); return; }
            int wrote = iuwp_audio_output(n ? samples : 0, n, pcm->rate);
            // An empty query returns full capacity once the last frame drains.
            // Release a stalled device rather than keeping the player alive forever.
            if (wrote < 0 || (!n && (unsigned)wrote == sessionCapacity) || stalled >= 2500) {
                ok = wrote >= 0 && !n && (unsigned)wrote == sessionCapacity;
                owner = 0;
                releaseEndpoint();
                os_unfair_lock_unlock(&sessionLock);
                break;
            }
            if (n) clipPosition += wrote;
            os_unfair_lock_unlock(&sessionLock);
            if (!n || !wrote) { ++stalled; usleep(2000); continue; }
            stalled = 0;
            for (int i = 0; i < wrote; ++i)
                nonzero += samples[2*i] != 0 || samples[2*i+1] != 0;
            at += wrote;
        }
        LOG("clip submitted=%u nonzero=%u ok=%d\n", at - offset, nonzero, ok);
        dispatch_async(&_dispatch_main_q, ^{
            id delegate = [player delegate];
            if ([delegate respondsToSelector:@selector(audioPlayerDidFinishPlaying:successfully:)])
                [delegate audioPlayerDidFinishPlaying:player successfully:ok];
        });
    });
    return 1;
}

static void installPlayer(void) {
    Class cls = objc_getClass("AVAudioPlayer");
    if (!cls) return;
    void *play = class_getInstanceMethod(cls, @selector(play));
    void *prepare = class_getInstanceMethod(cls, @selector(prepareToPlay));
    void *playing = class_getInstanceMethod(cls, @selector(isPlaying));
    void *stopMethod = class_getInstanceMethod(cls, @selector(stop));
    void *pause = class_getInstanceMethod(cls, @selector(pause));
    if (!play || !prepare || !playing || !stopMethod || !pause) return;
    nativePlay = method_setImplementation(play, playClip);
    nativePrepare = method_setImplementation(prepare, prepareClip);
    nativePlaying = method_setImplementation(playing, isPlayingClip);
    nativeStop = method_setImplementation(stopMethod, cancelClip);
    nativePause = method_setImplementation(pause, cancelClip);
}
