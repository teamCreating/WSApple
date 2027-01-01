// MIT, Copyright (c) 2026 ioswine contributors. See LICENSE.
// Single-contact delivery adapted from libsystem_kernel/src/touch.c,
// revision 6abc931e37d9c687ef03eb7d73f2ecf081ef236a.
#include "../../src/guest/present.h"

typedef struct { double x, y; } CGPoint;
typedef struct { CGPoint origin; struct { double width, height; } size; } CGRect;
typedef struct { uint32_t numer, denom; } Timebase;
typedef struct __IOHIDEvent *HIDEvent;

extern int pthread_main_np(void);
extern int mach_timebase_info(Timebase *);
extern Class objc_getClass(const char *);
extern void CFRelease(const void *);
extern HIDEvent IOHIDEventCreateDigitizerEvent(void *, uint64_t, uint32_t, uint32_t, uint32_t,
    uint32_t, uint32_t, double, double, double, double, double, uint32_t, uint32_t, uint32_t);
extern HIDEvent IOHIDEventCreateDigitizerFingerEvent(void *, uint64_t, uint32_t, uint32_t,
    uint32_t, double, double, double, double, double, uint32_t, uint32_t, uint32_t);
extern void IOHIDEventAppendEvent(HIDEvent, HIDEvent, uint32_t);
extern void IOHIDEventSetFloatValue(HIDEvent, uint32_t, double);
extern void IOHIDEventSetSenderID(HIDEvent, uint64_t);
extern void BKSHIDEventSetDigitizerInfo(HIDEvent, uint32_t, uint8_t, uint8_t, void *, double, float);

@class UIView, UIEvent;
__attribute__((objc_root_class))
@interface NSObject
+ (instancetype)new;
- (instancetype)retain;
- (void)release;
- (_Bool)respondsToSelector:(SEL)selector;
@end
// A local input view occupies the keyboard plane above application content.
// Custom window hit tests can otherwise route its taps to underlying views.
@class UIWindow;
UIView *iuwp_input_view;
@interface UIHitContext : NSObject
+ (_Bool)respondsToSelector:(SEL)selector;
+ (id)contextWithPoint:(CGPoint)point radius:(double)radius event:(UIEvent *)event;
@end
@interface UIView : NSObject
- (id)_hitTestWithContext:(id)context;
- (UIWindow *)window;
- (CGPoint)convertPoint:(CGPoint)point fromView:(id)view;
- (UIView *)hitTest:(CGPoint)point withEvent:(UIEvent *)event;
@end
@interface UIWindow : NSObject
- (CGRect)bounds;
- (unsigned)_contextId;
- (UIView *)hitTest:(CGPoint)point withEvent:(UIEvent *)event;
@end
@interface UIApplication : NSObject
+ (instancetype)sharedApplication;
- (UIEvent *)_touchesEventForWindow:(UIWindow *)window;
- (void)sendEvent:(UIEvent *)event;
@end
@interface UITouch : NSObject
- (UIView *)view;
- (long)phase;
- (void)setWindow:(UIWindow *)window;
- (void)setView:(UIView *)view;
- (void)_setResponder:(id)target;
- (void)setPhase:(long)phase;
- (void)setTimestamp:(double)time;
- (void)setInitialTouchTimestamp:(double)time;
- (void)_setLocationInWindow:(CGPoint)point resetPrevious:(_Bool)reset;
- (void)_setIsFirstTouchForView:(_Bool)first;
- (void)_setHidEvent:(HIDEvent)finger;
- (void)setTapCount:(unsigned long)count;
@end
@interface UIEvent : NSObject
- (void)_clearTouches;
- (void)_setHIDEvent:(HIDEvent)hand;
- (void)_setTimestamp:(double)time;
- (void)_addTouch:(UITouch *)touch forDelayedDelivery:(_Bool)delayed;
- (void)_removeTouch:(UITouch *)touch;
@end

enum { began, moved, stationary, ended, cancelled };
enum {
    maxTouches = 10,
    handType = 3, collection = 2, displayIntegrated = 0x80000,
    rangeMask = 1, touchMask = 2, positionMask = 4, cancelMask = 0x80,
    majorRadius = 0xb0014, minorRadius = 0xb0015
};

// Main thread only. A missed press owns its pointer slot until release, but
// has no UITouch. Entering a view during that gesture must not start a new one.
static struct {
    UIWindow *window;
    UITouch *touch;
    uint32_t pointer;
    double start;
    float x, y;
} slots[maxTouches];

static _Bool methods(id object, const SEL *required) {
    for (; *required; ++required)
        if (![object respondsToSelector:*required]) return 0;
    return 1;
}

static void releaseSlotTouch(int index) {
    [slots[index].touch release];
    slots[index].touch = 0;
}

static void clearSlot(int index) {
    releaseSlotTouch(index);
    [slots[index].window release];
    slots[index].window = 0;
    slots[index].pointer = 0;
    slots[index].start = 0;
    slots[index].x = 0;
    slots[index].y = 0;
}

static int findSlot(uint32_t id) {
    for (int i = 0; i < maxTouches; ++i)
        if (slots[i].window && slots[i].pointer == id) return i;
    return -1;
}

static int freeSlot(void) {
    for (int i = 0; i < maxTouches; ++i)
        if (!slots[i].window) return i;
    return -1;
}

static _Bool machTicks(uint64_t ns, uint64_t *ticks) {
    static Timebase clock;
    if (!clock.numer && mach_timebase_info(&clock)) return 0;
    if (!clock.numer || !clock.denom) return 0;
    // Avoid overflowing ns * denom before the division.
    uint64_t whole = ns / clock.numer;
    uint64_t part = (ns % clock.numer) * clock.denom / clock.numer;
    if (whole > (UINT64_MAX - part) / clock.denom) return 0;
    *ticks = whole * clock.denom + part;
    return 1;
}

static int deliver(UIWindow *window, const IuwpPointer *p, long phase, int changedIdx,
                   const int *activeIdx, int activeCount, HIDEvent hand, const HIDEvent *fingers) {
    UIApplication *app = [UIApplication sharedApplication];
    if (![app respondsToSelector:@selector(_touchesEventForWindow:)]) return -1;
    UIEvent *event = [app _touchesEventForWindow:window];
    UITouch *touch = slots[changedIdx].touch;
    if (!methods(event, (SEL[]){@selector(_clearTouches), @selector(_setHIDEvent:),
            @selector(_setTimestamp:), @selector(_addTouch:forDelayedDelivery:),
            @selector(_removeTouch:), 0})) return -1;
    if (phase == began) {
        if (!methods(touch, (SEL[]){@selector(setWindow:), @selector(setView:),
                @selector(setPhase:), @selector(setTimestamp:), @selector(setInitialTouchTimestamp:),
                @selector(_setLocationInWindow:resetPrevious:), @selector(_setIsFirstTouchForView:),
                @selector(_setHidEvent:), @selector(setTapCount:), 0})) return -1;
        [touch setWindow:window];
    }
    CGRect b = [window bounds];
    CGPoint point = {b.origin.x + p->x * b.size.width, b.origin.y + p->y * b.size.height};
    double now = p->time_ns / 1e9;
    HIDEvent changedFinger = 0;
    for (int k = 0; k < activeCount; ++k) {
        if (activeIdx[k] == changedIdx) {
            changedFinger = fingers[k];
            break;
        }
    }
    [touch setPhase:phase];
    [touch setTimestamp:now];
    [touch _setLocationInWindow:point resetPrevious:phase == began];
    [touch _setHidEvent:changedFinger];
    [event _clearTouches];
    [event _setHIDEvent:hand];
    [event _setTimestamp:now];
    if (phase == began) {
        [touch setInitialTouchTimestamp:slots[changedIdx].start];
        [touch setTapCount:1];
        UIView *hit = 0;
        if (iuwp_input_view && [iuwp_input_view window] == window) {
            CGPoint local = [iuwp_input_view convertPoint:point fromView:window];
            hit = [iuwp_input_view hitTest:local withEvent:event];
        }
        if (!hit) hit = [window hitTest:point withEvent:event];
        if (!hit) {
            releaseSlotTouch(changedIdx);
            return 0;
        }
        _Bool firstForView = 1;
        for (int k = 0; k < activeCount; ++k) {
            int j = activeIdx[k];
            if (j != changedIdx && [slots[j].touch view] == hit) {
                firstForView = 0;
                break;
            }
        }
        [touch _setIsFirstTouchForView:firstForView];
        [touch setView:hit];
        // A hosting view can contain several distinct gesture responders.
        // Resolve in window coordinates before UIKit collects recognizers in
        // _addTouch:. Keep the view for coordinate conversion and tracking.
        Class factory = objc_getClass("_UIHitTestContext");
        if ([factory respondsToSelector:@selector(contextWithPoint:radius:event:)] &&
            [hit respondsToSelector:@selector(_hitTestWithContext:)] &&
            [touch respondsToSelector:@selector(_setResponder:)]) {
            id context = [factory contextWithPoint:point radius:0 event:event];
            id target = context ? [hit _hitTestWithContext:context] : 0;
            if (target && target != hit) [touch _setResponder:target];
        }
    }
    for (int k = 0; k < activeCount; ++k) {
        int j = activeIdx[k];
        UITouch *t = slots[j].touch;
        if (j != changedIdx) {
            [t setPhase:stationary];
            [t setTimestamp:now];
            [t _setHidEvent:fingers[k]];
        }
        [event _addTouch:t forDelayedDelivery:0];
    }
    [app sendEvent:event];
    // UIKit may cancel any active contact synchronously during dispatch.
    for (int k = 0; k < activeCount; ++k) {
        int j = activeIdx[k];
        UITouch *t = slots[j].touch;
        long current = [t phase];
        if (current == began || current == moved) [t setPhase:stationary];
        if (current == ended || current == cancelled) {
            [event _removeTouch:t];
            releaseSlotTouch(j);
        }
    }
    return 0;
}

static int digitizer(UIWindow *window, const IuwpPointer *p, long phase, int changedIdx) {
    uint64_t ticks;
    if (!machTicks(p->time_ns, &ticks)) return -1;
    int activeIdx[maxTouches];
    int activeCount = 0;
    for (int i = 0; i < maxTouches; ++i) {
        if (slots[i].window == window && slots[i].touch)
            activeIdx[activeCount++] = i;
    }
    unsigned anyPressed = (phase == began || phase == moved) || activeCount > 1;
    unsigned handMask = phase == moved ? positionMask : rangeMask | touchMask;
    if (phase == began) handMask |= positionMask;
    if (phase == cancelled) handMask |= cancelMask;
    HIDEvent hand = IOHIDEventCreateDigitizerEvent(0, ticks, handType, 0, 0, handMask, 0,
        p->x, p->y, 0, 0, 0, 1, anyPressed, collection | displayIntegrated);
    if (!hand) return -1;
    HIDEvent fingers[maxTouches] = {0};
    for (int k = 0; k < activeCount; ++k) {
        int i = activeIdx[k];
        _Bool isChanged = i == changedIdx;
        unsigned fMask = isChanged ? handMask : 0;
        unsigned fPressed = isChanged ? (phase == began || phase == moved) : 1;
        // ioswine uses slot + 2 as the finger path identity.
        HIDEvent finger = IOHIDEventCreateDigitizerFingerEvent(0, ticks, (uint32_t)i, (uint32_t)(i + 2),
            fMask, slots[i].x, slots[i].y, 0, fPressed, 0, fPressed, fPressed, displayIntegrated);
        if (!finger) {
            for (int m = 0; m < k; ++m) CFRelease(fingers[m]);
            CFRelease(hand);
            return -1;
        }
        IOHIDEventSetFloatValue(finger, majorRadius, 0);
        IOHIDEventSetFloatValue(finger, minorRadius, 0);
        IOHIDEventAppendEvent(hand, finger, 0);
        fingers[k] = finger;
    }
    unsigned context = [window respondsToSelector:@selector(_contextId)] ? [window _contextId] : 0;
    if (context) {
        BKSHIDEventSetDigitizerInfo(hand, context, 0, 0, 0, slots[changedIdx].start, 1);
        IOHIDEventSetSenderID(hand, context);
    }
    int result = deliver(window, p, phase, changedIdx, activeIdx, activeCount, hand, fingers);
    for (int k = 0; k < activeCount; ++k) CFRelease(fingers[k]);
    CFRelease(hand);
    return result;
}

// Borrow the hit-test target while UIKit still owns a current touch.
void *iuwp_touched_view(void) {
    for (int i = 0; i < maxTouches; ++i)
        if (slots[i].touch && [slots[i].touch phase] != cancelled)
            return [slots[i].touch view];
    return 0;
}

unsigned iuwp_active_touch_count(void) {
    unsigned count = 0;
    for (int i = 0; i < maxTouches; ++i)
        if (slots[i].window) ++count;
    return count;
}

int iuwp_deliver_pointer(void *window, const IuwpPointer *event) {
    if (!window || !event || !pthread_main_np() ||
        !(event->x >= 0 && event->x <= 1 && event->y >= 0 && event->y <= 1)) return -1;
    long phase;
    switch (event->phase) {
        case IUWP_POINTER_DOWN: phase = began; break;
        case IUWP_POINTER_MOVE: phase = moved; break;
        case IUWP_POINTER_UP: phase = ended; break;
        case IUWP_POINTER_CANCEL: phase = cancelled; break;
        default: return -1;
    }
    @autoreleasepool {
        int idx = findSlot(event->id);
        if (phase == began) {
            if (idx >= 0) return -1;
            idx = freeSlot();
            if (idx < 0) return -1;
            slots[idx].touch = [objc_getClass("UITouch") new];
            if (!slots[idx].touch) return -1;
            slots[idx].window = [(UIWindow *)window retain];
            slots[idx].pointer = event->id;
            slots[idx].start = event->time_ns / 1e9;
            slots[idx].x = event->x;
            slots[idx].y = event->y;
        } else {
            if (idx < 0 || slots[idx].window != window) return -1;
            if (phase != cancelled) {
                slots[idx].x = event->x;
                slots[idx].y = event->y;
            }
        }
        // A recognizer can cancel any active touch between pointer samples.
        for (int i = 0; i < maxTouches; ++i) {
            if (slots[i].window == window && slots[i].touch) {
                long previous = [slots[i].touch phase];
                if (previous == ended || previous == cancelled) releaseSlotTouch(i);
            }
        }
        int result = slots[idx].touch ? digitizer((UIWindow *)window, event, phase, idx) : 0;
        if (result || phase == ended || phase == cancelled) clearSlot(idx);
        return result;
    }
}
