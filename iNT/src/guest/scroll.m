// SPDX-License-Identifier: GPL-3.0-or-later
// Adapted from ioswine libsystem_kernel/src/cadisplay.c (MIT,
// Copyright (c) 2026 ioswine contributors, see third_party/ioswine/LICENSE).
// The local compositor has no display server to pulse CADisplayLink. Drive
// app callbacks and the UIKit scroll integrator from the main run loop.
#include "runloop.h"

extern Class objc_getClass(const char *);
extern void *class_getClassMethod(Class, SEL);
extern void *class_getInstanceMethod(Class, SEL);
extern void *method_setImplementation(void *, void *);
extern unsigned method_getNumberOfArguments(void *);
extern void method_getReturnType(void *, char *, unsigned long);
extern void method_getArgumentType(void *, unsigned, char *, unsigned long);
extern const char *class_getImageName(Class);
extern Class class_getSuperclass(Class);
extern Class object_getClass(id);
extern const char *class_getName(Class);
extern int strcmp(const char *, const char *);
extern int strncmp(const char *, const char *, unsigned long);
extern int snprintf(char *, unsigned long, const char *, ...);
extern id objc_getAssociatedObject(id, const void *);
extern void objc_setAssociatedObject(id, const void *, id, unsigned long);
extern double CACurrentMediaTime(void);
extern char *getenv(const char *);
extern void iuwp_scroll_step(void);
extern void iuwp_view_graph_step(void);
extern _Bool iuwp_in_background(void);

__attribute__((objc_root_class))
@interface NSObject { Class isa; }
+ (instancetype)new;
- (instancetype)retain;
- (void)release;
- (void)dealloc;
- (_Bool)isKindOfClass:(Class)cls;
- (_Bool)respondsToSelector:(SEL)selector;
- (void *)methodForSelector:(SEL)action;
@end
@interface NSRunLoop : NSObject
- (CFRunLoopRef)getCFRunLoop;
@end
@interface CADisplayLink : NSObject
- (_Bool)isPaused;
- (long)preferredFramesPerSecond;
@end
@interface UIScrollView : NSObject
- (void)_smoothScrollWithUpdateTime:(double)time;
@end

static const double period = 1. / 60;
static char key;
static _Bool diagnostics, uncapped;

@interface IUWPDisplayClock : NSObject {
@public
    id target;
    SEL action;
    _Bool takesLink, delivering, viewGraph;
    unsigned calls;
    CFRunLoopTimerRef timer;
    double time, interval, nextPulse;
}
@end
@implementation IUWPDisplayClock
- (void)dealloc {
    if (timer) {
        CFRunLoopTimerInvalidate(timer);
        CFRelease(timer);
    }
    [target release];
    [super dealloc];
}
@end

static IUWPDisplayClock *clockFor(id link) {
    return objc_getAssociatedObject(link, &key);
}

static double (*originalTime)(id, SEL), (*originalTargetTime)(id, SEL), (*originalDuration)(id, SEL);
static double timestamp(id link, SEL cmd) {
    IUWPDisplayClock *clock = clockFor(link);
    return clock && clock->action && clock->calls ? clock->time : originalTime(link, cmd);
}
static double targetTimestamp(id link, SEL cmd) {
    IUWPDisplayClock *clock = clockFor(link);
    return clock && clock->action && clock->calls ? clock->time + clock->interval : originalTargetTime(link, cmd);
}
static double duration(id link, SEL cmd) {
    IUWPDisplayClock *clock = clockFor(link);
    return clock && clock->action ? period : originalDuration(link, cmd);
}

static void deliver(IUWPDisplayClock *clock, CADisplayLink *link) {
    long fps = [link preferredFramesPerSecond];
    double interval = fps > 0 && fps < 60 ? 1. / fps : period;
    double now = CACurrentMediaTime();
    // Opt in only for application links running at the full display rate.
    // Keep media time real and leave explicit lower rates and scrolls alone.
    _Bool immediate = uncapped && interval == period;
    if (clock->calls && (now <= clock->time ||
        (!immediate && now - clock->time < interval - period / 2))) return;
    // Anchor full-rate links to a monotonic refresh grid. Coalesce stale
    // pulses after a long callback, pause or mode switch instead of replaying
    // a backlog. Lower preferred rates still use the regular timer gate.
    if (!immediate && interval == period) {
        if (!clock->nextPulse || now - clock->nextPulse >= period)
            clock->nextPulse = now;
        clock->nextPulse += period;
    } else clock->nextPulse = 0;
    clock->time = now;
    clock->interval = interval;
    clock->delivering = 1;
    ++clock->calls;
    void *callback = [clock->target methodForSelector:clock->action];
    if (clock->takesLink)
        ((void (*)(id, SEL, id))callback)(clock->target, clock->action, link);
    else
        ((void (*)(id, SEL))callback)(clock->target, clock->action);
    clock->delivering = 0;
    if (clock->viewGraph) iuwp_view_graph_step();
    if ((immediate || clock->nextPulse) && CFRunLoopTimerIsValid(clock->timer)) {
        // A repeating CF timer normally skips the tick crossed during a
        // callback. Keep one pending pulse, serviced on the next run-loop
        // turn. Never invoke a callback recursively or adjust guest time.
        double remaining = immediate ? 0 : clock->nextPulse - CACurrentMediaTime();
        CFRunLoopTimerSetNextFireDate(clock->timer, CFAbsoluteTimeGetCurrent() +
                                     (remaining > 0 ? remaining : 0));
    }
    if (diagnostics && (clock->calls == 1 || !(clock->calls % 60))) {
        char line[128];
        int n = snprintf(line, sizeof line, "iUWPUIKit display link callbacks=%u time=%.6f\n", clock->calls, now);
        if (n > 0 && (unsigned)n < sizeof line) write(2, line, n);
    }
}

static void pulse(CFRunLoopTimerRef timer, void *context) {
    @autoreleasepool {
        CADisplayLink *link = (id)context;
        IUWPDisplayClock *clock = clockFor(link);
        if (!clock || clock->timer != timer || clock->delivering || [link isPaused] || iuwp_in_background()) return;
        // The last callback can invalidate the link and release its target.
        [link retain];
        [clock retain];
        if (clock->action) {
            deliver(clock, link);
            [clock release];
            [link release];
            return;
        }
        // iOS 27.3's _smoothScrollDisplayLink: takes its update time from
        // UIKit's display scheduler, not the link's timestamp. Local drawing
        // can stall that clock, then skip the entire page transition. Feed
        // the same UIKit integrator a monotonic time in steps of at most
        // two refresh intervals, even after a slow bitmap capture.
        double now = CACurrentMediaTime();
        double limit = clock->time + 2 * period;
        clock->time = now < limit ? now : limit;
        [clock->target _smoothScrollWithUpdateTime:clock->time];
        iuwp_scroll_step();
        [clock release];
        [link release];
    }
}

static id (*makeLink)(id, SEL, id, id, SEL);
static void (*addLink)(id, SEL, NSRunLoop *, id);
static void (*removeLink)(id, SEL, NSRunLoop *, id);
static void (*invalidateLink)(id, SEL);

// Schedule application callbacks and the SwiftUI view graph.
// Leave QuartzCore and UIKit's own private scheduler callbacks alone.
static unsigned clientArguments(id target, SEL action, _Bool *viewGraph) {
    Class cls = object_getClass(target);
    // Delegate proxies and KVO subclasses allocated at runtime have no
    // Mach-O image. Classify them by the nearest image-backed superclass,
    // but validate the actual callback dispatched on the concrete target.
    const char *image = 0;
    for (Class owner = cls; owner && !image; owner = class_getSuperclass(owner))
        image = class_getImageName(owner);
    if (!image) return 0;
    // SwiftUI schedules the app's view graph on a framework-owned link.
    // Without pulses an entrance animation can remain at its initial opacity.
    *viewGraph = !strcmp(image, "/System/Library/Frameworks/SwiftUICore.framework/SwiftUICore") &&
                 !strcmp(class_getName(cls), "SwiftUI.ViewGraphDisplayLink");
    if (!*viewGraph && strncmp(image, "/App/", 5)) return 0;
    void *method = class_getInstanceMethod(cls, action);
    if (!method) return 0;
    char type[8];
    method_getReturnType(method, type, sizeof type);
    if (type[0] != 'v') return 0;
    unsigned args = method_getNumberOfArguments(method);
    if (args == 2) return args;
    if (args != 3) return 0;
    method_getArgumentType(method, 2, type, sizeof type);
    return type[0] == '@' ? args : 0;
}

static id create(id cls, SEL cmd, id display, id target, SEL action) {
    id link = makeLink(cls, cmd, display, target, action);
    if (!link || !target || !action) return link;
    _Bool scroll = action == @selector(_smoothScrollDisplayLink:) &&
        [target isKindOfClass:objc_getClass("UIScrollView")] &&
        [target respondsToSelector:@selector(_smoothScrollWithUpdateTime:)];
    _Bool viewGraph = 0;
    unsigned args = scroll ? 0 : clientArguments(target, action, &viewGraph);
    if (!viewGraph && CFRunLoopGetCurrent() != CFRunLoopGetMain()) return link;
    if (scroll || args) {
        IUWPDisplayClock *clock = [IUWPDisplayClock new];
        CFRunLoopTimerContext context = {.info = link};
        clock->target = [target retain];
        clock->action = scroll ? 0 : action;
        clock->takesLink = args == 3;
        clock->viewGraph = viewGraph;
        clock->time = CACurrentMediaTime();
        clock->timer = CFRunLoopTimerCreate(0, CFAbsoluteTimeGetCurrent() + period, period, 0, 0, pulse, &context);
        if (clock->timer) objc_setAssociatedObject(link, &key, clock, 1); // RETAIN_NONATOMIC
        [clock release];
    }
    return link;
}

// Keep the original scheduling and ownership. The timer borrows its link,
// is owned by the associated clock, and follows the same run-loop modes.
// SwiftUI can move rendering to its own run loop after the first pulse.
// Follow the link's actual destination instead of forcing UI work onto it.
static void add(id link, SEL cmd, NSRunLoop *loop, id mode) {
    addLink(link, cmd, loop, mode);
    IUWPDisplayClock *clock = clockFor(link);
    if (clock) {
        CFRunLoopRef destination = [loop getCFRunLoop];
        if (destination && (clock->viewGraph || destination == CFRunLoopGetMain()))
            CFRunLoopAddTimer(destination, clock->timer, (CFStringRef)mode);
    }
}

static void removeMode(id link, SEL cmd, NSRunLoop *loop, id mode) {
    IUWPDisplayClock *clock = clockFor(link);
    if (clock) {
        CFRunLoopRef destination = [loop getCFRunLoop];
        if (destination && (clock->viewGraph || destination == CFRunLoopGetMain()))
            CFRunLoopRemoveTimer(destination, clock->timer, (CFStringRef)mode);
    }
    removeLink(link, cmd, loop, mode);
}

static void invalidate(id link, SEL cmd) {
    IUWPDisplayClock *clock = clockFor(link);
    if (clock) {
        CFRunLoopTimerInvalidate(clock->timer);
        objc_setAssociatedObject(link, &key, 0, 0);
    }
    invalidateLink(link, cmd);
}

void iuwp_install_display_clock(_Bool trace) {
    diagnostics = trace;
    const char *mode = getenv("IUWP_UNCAPPED");
    uncapped = mode && mode[0] == '1' && !mode[1];
    Class cls = objc_getClass("CADisplayLink");
    if (!cls || makeLink) return;
    void *factory = class_getClassMethod(cls, @selector(displayLinkWithDisplay:target:selector:));
    void *schedule = class_getInstanceMethod(cls, @selector(addToRunLoop:forMode:));
    void *unschedule = class_getInstanceMethod(cls, @selector(removeFromRunLoop:forMode:));
    void *stop = class_getInstanceMethod(cls, @selector(invalidate));
    void *time = class_getInstanceMethod(cls, @selector(timestamp));
    void *next = class_getInstanceMethod(cls, @selector(targetTimestamp));
    void *frame = class_getInstanceMethod(cls, @selector(duration));
    if (!factory || !schedule || !unschedule || !stop || !time || !next || !frame ||
        !class_getInstanceMethod(cls, @selector(preferredFramesPerSecond)) ||
        !class_getInstanceMethod(cls, @selector(isPaused))) return;
    originalTime = method_setImplementation(time, timestamp);
    originalTargetTime = method_setImplementation(next, targetTimestamp);
    originalDuration = method_setImplementation(frame, duration);
    addLink = method_setImplementation(schedule, add);
    removeLink = method_setImplementation(unschedule, removeMode);
    invalidateLink = method_setImplementation(stop, invalidate);
    makeLink = method_setImplementation(factory, create);
}
