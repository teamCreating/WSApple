// Short, in-memory mono PCM. Verify replay and the main-loop completion callback.
extern int CFRunLoopRunInMode(void *, double, unsigned char);
extern void *const kCFRunLoopDefaultMode;
@interface NSObject
+ (id)new;
+ (id)alloc;
@end
@interface NSData : NSObject
+ (id)dataWithBytes:(const void *)bytes length:(unsigned long)length;
@end
@interface AVAudioPlayer : NSObject
- (id)initWithData:(id)data error:(id *)error;
- (void)setDelegate:(id)delegate;
- (_Bool)prepareToPlay;
- (_Bool)play;
- (_Bool)isPlaying;
- (void)stop;
@end

static unsigned completions;
@interface Probe : NSObject
@end
@implementation Probe
- (void)audioPlayerDidFinishPlaying:(id)player successfully:(_Bool)ok {
    completions += ok ? 1 : 100;
}
@end

int main(void) {
    @autoreleasepool {
        struct {
            char riff[4]; unsigned size; char wave[8]; unsigned formatSize;
            unsigned short encoding, channels; unsigned rate, bytesPerSecond;
            unsigned short alignment, bits; char data[4]; unsigned bytes;
            short samples[4800];
        } wav = {"RIFF", sizeof wav - 8, "WAVEfmt ", 16, 1, 1, 24000, 48000, 2, 16,
                 "data", sizeof wav.samples, {0}};
        for (int i = 0; i < 4800; ++i) wav.samples[i] = (i / 24) % 2 ? 128 : -128;
        id data = [NSData dataWithBytes:&wav length:sizeof wav];
        AVAudioPlayer *player = [[AVAudioPlayer alloc] initWithData:data error:0];
        [player setDelegate:[Probe new]];
        if (![player prepareToPlay] || ![player play]) return 1;
        [player stop];
        if ([player isPlaying]) return 2;
        for (unsigned i = 1; i <= 2; ++i) {
            if (![player play] || ![player isPlaying]) return 3;
            for (unsigned j = 0; j < 100 && completions < i; ++j)
                CFRunLoopRunInMode(kCFRunLoopDefaultMode, .05, 0);
            if (completions != i || [player isPlaying]) return 4;
        }
        return 0;
    }
}
