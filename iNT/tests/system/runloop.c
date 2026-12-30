#include "../../src/guest/runloop.h"

typedef struct __CFFileDescriptor *CFFileDescriptorRef;
typedef void (*DescriptorCallback)(CFFileDescriptorRef, unsigned long, void *);
extern int kqueue(void);
extern CFFileDescriptorRef CFFileDescriptorCreate(CFAllocatorRef, int, unsigned char,
                                                   DescriptorCallback, const void *);
extern int CFFileDescriptorGetNativeDescriptor(CFFileDescriptorRef);
extern void CFFileDescriptorEnableCallBacks(CFFileDescriptorRef, unsigned long);
extern void CFFileDescriptorInvalidate(CFFileDescriptorRef);

static void descriptorReady(CFFileDescriptorRef ref, unsigned long mask, void *context) {
    (void)ref;
    (void)mask;
    (void)context;
}

struct Probe {
    CFRunLoopRef loop;
    CFRunLoopTimerRef timer;
    double fired;
    unsigned calls;
};

static void fire(CFRunLoopTimerRef timer, void *context) {
    struct Probe *probe = context;
    if (timer == probe->timer && CFRunLoopGetCurrent() == probe->loop)
        probe->fired = CFAbsoluteTimeGetCurrent();
    ++probe->calls;
    CFRunLoopStop(probe->loop);
}

int main(void) {
    enum { kCFRunLoopRunStopped = 2 };
    struct Probe probe = {.loop = CFRunLoopGetCurrent()};
    if (!probe.loop || probe.loop != CFRunLoopGetMain()) return 1;
    CFRunLoopTimerContext context = {.info = &probe};
    double deadline = CFAbsoluteTimeGetCurrent() + 0.25;
    probe.timer = CFRunLoopTimerCreate(0, deadline, 0, 0, 0, fire, &context);
    if (!probe.timer || !CFRunLoopTimerIsValid(probe.timer)) return 2;
    CFRunLoopAddTimer(probe.loop, probe.timer, kCFRunLoopDefaultMode);
    int reason = CFRunLoopRunInMode(kCFRunLoopDefaultMode, 2.0, 0);
    CFRunLoopTimerInvalidate(probe.timer);
    int valid = CFRunLoopTimerIsValid(probe.timer);
    CFRelease(probe.timer);
    if (reason != kCFRunLoopRunStopped) return 3;
    if (probe.calls != 1 || probe.fired < deadline) return 4;
    if (valid) return 5;
    // PowerlogCore wraps an existing kqueue. CoreFoundation duplicates it
    // with F_DUPFD_CLOEXEC before it can enable read callbacks.
    int fd = kqueue();
    if (fd < 0) return 7;
    CFFileDescriptorRef descriptor = CFFileDescriptorCreate(0, fd, 1, descriptorReady, 0);
    if (!descriptor || CFFileDescriptorGetNativeDescriptor(descriptor) != fd) return 8;
    CFFileDescriptorEnableCallBacks(descriptor, 1);
    CFFileDescriptorInvalidate(descriptor);
    CFRelease(descriptor);
    static const char ok[] = "runloop ok\n";
    return write(1, ok, sizeof ok - 1) == sizeof ok - 1 ? 0 : 6;
}
