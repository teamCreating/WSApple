// SPDX-License-Identifier: GPL-3.0-or-later
// Input timing based on ioswine libsystem_kernel/src/{touch,snapshot}.c (MIT,
// Copyright (c) 2026 ioswine contributors, see third_party/ioswine/LICENSE).
// ARM64 guest bridge. UIKit owns the application, its delegates and its run loop.
#include "present.h"
#include "picker.h"
#include "runloop.h"

extern _Bool iuwp_capture_edges;
extern unsigned iuwp_idle_skip_limit;
extern _Bool iuwp_cache_model, iuwp_reuse_followup, iuwp_reused_model;
extern _Bool iuwp_model_changed(void);
extern _Bool iuwp_defer_layout;
extern _Bool iuwp_update_number_pad(void *window);
extern _Bool iuwp_wheel(void *window, const IuwpInput *event, _Bool refill);
extern _Bool iuwp_composed_pan(void *window, uint32_t frame);
extern IuwpList iuwp_list_bounds(void *, double, unsigned, void **);
extern IuwpList (*iuwp_list_hint)(void *, double, unsigned, void **);
extern int iuwp_compose_windows(_Bool *animating, _Bool preview, _Bool yieldToWheel);
extern double CACurrentMediaTime(void);
extern void iuwp_install_display_clock(_Bool trace);
extern void iuwp_install_groups(void);
extern void iuwp_install_audio(_Bool trace);
extern void iuwp_install_webkit(_Bool trace);
extern void *iuwp_key_window(void);
extern int iuwp_deliver_pointer(void *, const IuwpPointer *);
extern void *iuwp_touched_view(void);
extern unsigned iuwp_active_touch_count(void);
extern _Bool iuwp_web_tap(void *, void *, double, double);
extern void *iuwp_selection_candidate(void *hit);
extern void iuwp_focus_selection(void *window, void *candidate);
extern _Bool iuwp_deliver_key(void *, const IuwpInput *);
extern _Bool iuwp_ime_caret_rect(void *, double[4]);
extern _Bool (*iuwp_ime_caret_hint)(void *, double[4]);
extern char *getenv(const char *);
extern int strcmp(const char *, const char *);
extern Class objc_getClass(const char *);
extern void *class_getClassMethod(Class, SEL);
extern void *method_setImplementation(void *, void *);
extern id const UIApplicationDidBecomeActiveNotification;
extern id const UIApplicationDidEnterBackgroundNotification;
extern const unsigned long UIBackgroundTaskInvalid;

__attribute__((objc_root_class))
@interface NSObject
+ (Class)class;
- (_Bool)respondsToSelector:(SEL)selector;
@end
// RunningBoard's disconnected handle retains the application identity but
// has no live instance. FrontBoard requires a positive PID when registering
// an event source. Use the guest kernel's own token, never a host-side PID.
typedef struct { unsigned words[8]; } GuestAuditToken;
extern unsigned mach_task_self_;
extern int task_info(unsigned, int, unsigned *, unsigned *);
extern int getpid(void);
extern void dispatch_once_f(long *, void *, void (*)(void *));
extern void *class_getInstanceMethod(Class, SEL);

@interface NSObject (IUWPProcess)
+ (id)alloc;
+ (id)identifierForCurrentProcess;
+ (id)instanceWithIdentifier:(id)identifier identity:(id)identity;
+ (id)tokenFromAuditToken:(GuestAuditToken)token;
- (int)pid;
- (id)identity;
- (id)initWithInstance:(id)instance auditToken:(id)token bundleData:(id)data
           manageFlags:(unsigned long long)flags beforeTranslocationBundlePath:(id)path
        executablePath:(id)executable cache:(_Bool)cache;
@end

static id (*originalCurrentProcess)(id, SEL);
static id localProcess;

static void createLocalProcess(void *context) {
    id handle = (id)context;
    Class identifier = objc_getClass("RBSProcessIdentifier");
    Class instance = objc_getClass("RBSProcessInstance");
    Class token = objc_getClass("RBSAuditToken");
    Class process = objc_getClass("RBSProcessHandle");
    if (!class_getClassMethod(identifier, @selector(identifierForCurrentProcess)) ||
        !class_getClassMethod(instance, @selector(instanceWithIdentifier:identity:)) ||
        !class_getClassMethod(token, @selector(tokenFromAuditToken:)) ||
        !class_getInstanceMethod(process, @selector(identity)) ||
        !class_getInstanceMethod(process, @selector(initWithInstance:auditToken:bundleData:manageFlags:beforeTranslocationBundlePath:executablePath:cache:)))
        return;
    GuestAuditToken audit = {0};
    unsigned count = 8;
    if (task_info(mach_task_self_, 15 /* TASK_AUDIT_TOKEN */, audit.words, &count) ||
        count != 8 || audit.words[5] != (unsigned)getpid()) return;
    id identity = [handle identity];
    id current = [identifier identifierForCurrentProcess];
    id selfToken = [token tokenFromAuditToken:audit];
    if (!identity || !current || !selfToken) return;
    id live = [instance instanceWithIdentifier:current identity:identity];
    if (!live) return;
    localProcess = [[process alloc] initWithInstance:live auditToken:selfToken bundleData:0
                                        manageFlags:0 beforeTranslocationBundlePath:0 executablePath:0 cache:0];
}

static id currentApplicationProcess(id type, SEL selector) {
    id handle = originalCurrentProcess(type, selector);
    if (!handle || [handle pid] > 0) return handle;
    static long once;
    dispatch_once_f(&once, handle, createLocalProcess);
    return localProcess ? localProcess : handle;
}

@interface NSNotificationCenter : NSObject
+ (instancetype)defaultCenter;
- (void)addObserver:(id)observer selector:(SEL)method name:(id)name object:(id)sender;
@end
@class NSString;
extern NSString *iuwp_private_group(void);
extern NSString *NSHomeDirectory(void);
@interface NSString : NSObject
+ (instancetype)stringWithUTF8String:(const char *)bytes;
+ (instancetype)stringWithFormat:(NSString *)format, ...;
+ (instancetype)stringWithContentsOfFile:(NSString *)path encoding:(unsigned long)encoding error:(id *)error;
- (_Bool)writeToFile:(NSString *)path atomically:(_Bool)atomic encoding:(unsigned long)encoding error:(id *)error;
@end
@interface NSUUID : NSObject
- (instancetype)init;
- (instancetype)initWithUUIDString:(NSString *)string;
- (NSString *)UUIDString;
@end

// An isolated app container has no trusted cross-app vendor registry. If
// LaunchServices cannot supply an IDFV, keep a random identity in this
// installation's Library. Never derive it from the host or an advertising ID.
static NSUUID *(*originalVendorID)(id, SEL);
static NSUUID *localVendorID;
static void loadVendorID(void *unused) {
    const unsigned long utf8 = 4;
    Class uuid = objc_getClass("NSUUID");
    NSString *path = [NSString stringWithFormat:@"%@/Library/.iuwp-idfv", NSHomeDirectory()];
    NSString *saved = [NSString stringWithContentsOfFile:path encoding:utf8 error:0];
    if (saved) localVendorID = [[uuid alloc] initWithUUIDString:saved];
    if (!localVendorID) {
        localVendorID = [[uuid alloc] init];
        [[localVendorID UUIDString] writeToFile:path atomically:1 encoding:utf8 error:0];
    }
}
static NSUUID *vendorID(id device, SEL selector) {
    NSUUID *value = originalVendorID(device, selector);
    if (value) return value;
    static long once;
    dispatch_once_f(&once, 0, loadVendorID);
    return localVendorID;
}
@interface NSBundle : NSObject
+ (instancetype)mainBundle;
- (NSString *)bundleIdentifier;
@end
@interface NSDictionary : NSObject
+ (instancetype)dictionaryWithContentsOfFile:(NSString *)path;
- (unsigned long)count;
- (_Bool)isEqualToDictionary:(NSDictionary *)other;
@end
@interface NSUserDefaults : NSObject
+ (instancetype)standardUserDefaults;
- (NSDictionary *)persistentDomainForName:(NSString *)name;
@end
@class UIWindow;
@interface UIApplication : NSObject
+ (instancetype)sharedApplication;
- (void)terminateWithSuccess;
- (unsigned long)beginBackgroundTaskWithExpirationHandler:(id)handler;
- (unsigned long)beginBackgroundTaskWithName:(id)name expirationHandler:(id)handler;
- (void)endBackgroundTask:(unsigned long)identifier;
@end

// Opt in through the application's principal class, leaving UIKit unchanged.
@interface IUWPLocalApplication : UIApplication
@end
@implementation IUWPLocalApplication
+ (_Bool)rendersLocally { return 1; }
// The desktop window owns this process for its lifetime. It has no
// RunningBoard service to grant or expire a background execution lease.
// Frameworks such as Core Data ask the application before requesting one.
- (_Bool)respondsToSelector:(SEL)selector {
    if (selector == @selector(beginBackgroundTaskWithExpirationHandler:) ||
        selector == @selector(beginBackgroundTaskWithName:expirationHandler:) ||
        selector == @selector(endBackgroundTask:)) return 0;
    return [super respondsToSelector:selector];
}
- (unsigned long)beginBackgroundTaskWithExpirationHandler:(id)handler {
    return UIBackgroundTaskInvalid;
}
- (unsigned long)beginBackgroundTaskWithName:(id)name expirationHandler:(id)handler {
    return UIBackgroundTaskInvalid;
}
- (void)endBackgroundTask:(unsigned long)identifier {}
@end

static _Bool trace, interactive, needsFrame, activationFrame;
static _Bool inputSource;
// SwiftUI's rendering run loop also checks lifecycle state before a pulse.
static _Atomic(_Bool) background;
extern void (*iuwp_frame_marker)(const char *);
extern int snprintf(char *, unsigned long, const char *, ...);

// Monotonic timestamps, independent of syscall tracing. Keep guest text,
// layer names and input coordinates out of the performance log.
static void frameMarker(const char *phase) {
    static double epoch;
    double now = CACurrentMediaTime();
    if (!epoch) epoch = now;
    char line[96];
    int n = snprintf(line, sizeof line, "iUWPFrame %llu %s\n",
                     (unsigned long long)((now - epoch) * 1000000), phase);
    if (n > 0 && (unsigned)n < sizeof line) write(2, line, n);
}
static double terminateAfter, nextPreferenceCheck, scrollQuietAt;
static unsigned followups;
#define TRACE(s) do { if (trace) write(2, "iUWPUIKit " s "\n", sizeof("iUWPUIKit " s)); } while (0)

// Foundation coalesces writes to an existing domain. Even synchronize
// can return before the file changes. Compare persistent domains only,
// excluding registered defaults and command-line overrides.
static _Bool domainPending(NSString *name) {
    if (!name) return 0;
    NSDictionary *current = [[NSUserDefaults standardUserDefaults] persistentDomainForName:name];
    NSString *format = [NSString stringWithUTF8String:"%@/Library/Preferences/%@.plist"];
    NSString *path = [NSString stringWithFormat:format, NSHomeDirectory(), name];
    NSDictionary *saved = [NSDictionary dictionaryWithContentsOfFile:path];
    if (![current count] && ![saved count]) return 0;
    return !saved || ![current isEqualToDictionary:saved];
}

static _Bool preferencesPending(void) {
    // Both domains share the same close deadline. Foundation already
    // stores named suites under this installation's Library/Preferences.
    return domainPending([[NSBundle mainBundle] bundleIdentifier]) ||
           domainPending(iuwp_private_group());
}

_Bool iuwp_in_background(void) { return background; }

// A synchronous bitmap can take longer than an entire swipe. Coalesce
// the main-thread scroll clock's pulses and sample the settled position.
void iuwp_scroll_step(void) {
    if (followups) scrollQuietAt = CACurrentMediaTime() + 3. / 60;
}

// Rendering can finish on a SwiftUI run loop after the last bitmap.
// Publish only a timestamp. All window access stays on the main thread.
static _Atomic(double) graphUpdatedAt;
void iuwp_view_graph_step(void) {
    graphUpdatedAt = CACurrentMediaTime();
}

static void tick(CFRunLoopTimerRef timer, void *context) {
    // touch.m retains the original window from DOWN through UP or CANCEL.
    static UIWindow *contact;
    static unsigned moves;
    static IuwpInput event;
    static _Bool pending, yieldedInput, slowPaint, tapLayout;
    static unsigned idleLimit;
    static _Bool deliveringKey;
    static double lastPaintStart, nextRefresh, holdUntil, motionUntil, panUntil, panLimit;
    static double nextModelCheck;
    static double actionTime;
    // A synchronous UIKit call can run a nested loop. Do not consume the
    // next key or expire a clipboard action while the first is in progress.
    if (deliveringKey) return;
    @autoreleasepool {
        if (background) {
            // Allow asynchronous writes scheduled by the scene delegates and
            // notification observers to run before UIKit tears down the app.
            if (iuwp_poll_background() == 1) {
                double now = CFAbsoluteTimeGetCurrent();
                if (!terminateAfter) terminateAfter = now + 1;
                else if (now >= terminateAfter && now >= nextPreferenceCheck) {
                    // Leave time for UIKit termination within the host's
                    // 12-second close deadline even if storage is read-only.
                    if (now < terminateAfter + 7 && preferencesPending()) {
                        if (!nextPreferenceCheck) TRACE("waiting for preferences");
                        nextPreferenceCheck = now + .4;
                        return;
                    }
                    UIApplication *app = [UIApplication sharedApplication];
                    if ([app respondsToSelector:@selector(terminateWithSuccess)]) {
                        TRACE("terminate");
                        [app terminateWithSuccess];
                    }
                }
            }
            return;
        }
        // A quiet scene still needs prompt input, but looking up every
        // scene, first responder and presented picker at the input rate
        // consumes the emulated main thread. Probe the host queue without
        // removing anything until UIKit has a target.
        static double nextInspection;
        if (interactive && !contact && !pending && !needsFrame && !followups) {
            double now = CACurrentMediaTime();
            if (now < nextRefresh && now < nextInspection &&
                graphUpdatedAt <= lastPaintStart && iuwp_input_waiting() == 0) return;
            nextInspection = now + .1;
        }
        UIWindow *window = contact ? contact : iuwp_key_window();
        if (!contact && iuwp_update_number_pad(window)) needsFrame = 1;
        if (!contact && window && iuwp_update_picker(window)) {
            needsFrame = 1;
            return;
        }
        // A visible scene can draw before any window becomes key. Leave
        // input queued until the scene has a target for it.
        // Keep DOWN, UP and distinct keyboard actions on separate turns.
        int status = window ? (pending ? 1 : iuwp_poll_input(&event)) : 0;
        if (status > 0) {
            actionTime = 0;
            nextModelCheck = 0;
            tapLayout = 0;
            if (iuwp_frame_marker) frameMarker("input");
            pending = 0;
        }
        _Bool wheel = status > 0 && event.key == IUWP_KEY_WHEEL;
        _Bool refilled = 0;
        if (wheel) {
            deliveringKey = 1;
            _Bool changed = interactive && !contact && iuwp_wheel(window, &event, 0);
            if (iuwp_frame_marker) frameMarker(changed ? "wheel" : "wheel-ignored");
            // The offset callback itself can outlast several trackpad samples.
            // Like move history, take at most one refill before layout. This
            // timer is the only consumer and deliveringKey guards re-entry.
            if (changed && !yieldedInput && !background && iuwp_wheel_waiting() == 1 &&
                iuwp_key_window() == window && iuwp_poll_input(&event) > 0) {
                if (event.key == IUWP_KEY_WHEEL) {
                    refilled = 1;
                    if (iuwp_frame_marker) frameMarker("input");
                    _Bool moved = iuwp_wheel(window, &event, 1);
                    if (iuwp_frame_marker) frameMarker(moved ? "wheel" : "wheel-ignored");
                } else {
                    pending = 1;
                }
            }
            deliveringKey = 0;
            if (changed) {
                // Wheel offsets are synchronous and have no inertial tail.
                // Keep one refresh for layout changes and list-edge capture,
                // preserving any pending tap/keyboard refreshes.
                if (!followups) followups = 1;
            } else if (!yieldedInput) return;
            needsFrame = 1;
        } else if (status > 0) {
            if (event.key) {
                deliveringKey = 1;
                double keyStart = interactive ? CACurrentMediaTime() : 0;
                _Bool handled = event.key == IUWP_INPUT_DOCUMENT_DROP ?
                    iuwp_open_dropped_documents(iuwp_key_window()) :
                    iuwp_deliver_key(contact ? iuwp_key_window() : window, &event);
                // Repeated backspace still goes through UIKit once per key.
                // Bound the batch and leave the next distinct event for its
                // own run-loop turn, including clipboard and pointer input.
                if (interactive && handled && !contact && event.key == IUWP_KEY_DELETE) {
                    for (unsigned i = 1; i < 8 && !background; ++i) {
                        if (iuwp_key_window() != window || iuwp_poll_input(&event) <= 0) break;
                        if (event.key != IUWP_KEY_DELETE) {
                            pending = 1;
                            break;
                        }
                        if (iuwp_frame_marker) frameMarker("input");
                        if (!iuwp_deliver_key(window, &event)) break;
                    }
                }
                deliveringKey = 0;
                if (!handled) TRACE("input ignored");
                else if (interactive) {
                    followups = 2;
                    actionTime = keyStart;
                    CFRunLoopTimerSetNextFireDate(timer, CFAbsoluteTimeGetCurrent());
                }
                needsFrame = 1;
                return;
            }
            if (event.pointer.phase == IUWP_POINTER_DOWN) {
                moves = 0;
                panUntil = panLimit = 0;
            }
            if (event.pointer.phase == IUWP_POINTER_MOVE) {
                // Like ioswine touch.c, dispatch the queued history together.
                // A slow bitmap capture between the first two moves can turn
                // a pan into a long press.
                uint32_t finger = event.pointer.id;
                // The host can refill its four samples while UIKit handles
                // the first batch. Drain at most one refill per timer turn.
                unsigned limit = interactive ? 2 * IUWP_MOVE_HISTORY : IUWP_MOVE_HISTORY;
                for (unsigned i = 0; i < limit; ++i) {
                    if (iuwp_deliver_pointer(window, &event.pointer)) {
                        contact = iuwp_active_touch_count() ? contact : 0;
                        TRACE("move delivery failed");
                        return;
                    }
                    needsFrame = 1;
                    if (moves < 2) ++moves;
                    if (iuwp_poll_input(&event) <= 0) break;
                    if (i + 1 == limit || event.key ||
                        event.pointer.phase != IUWP_POINTER_MOVE || event.pointer.id != finger) {
                        pending = 1;
                        break;
                    }
                }
                if (!interactive || !contact || moves < 2) return;
                if (!pending) {
                    // UIKit still receives every input. Only defer the model
                    // snapshot while the same list is moving on the host.
                    // A pause, release or the hard deadline forces a redraw.
                    if (event.composedListFrame && iuwp_composed_pan(window, event.composedListFrame)) {
                        double now = CACurrentMediaTime();
                        if (!panLimit) panLimit = now + 1.5;
                        if (now < panLimit) {
                            panUntil = now + .12;
                            if (iuwp_frame_marker) frameMarker("composed-pan");
                            return;
                        }
                    }
                    panUntil = panLimit = 0;
                    // Preview a live pan once UIKit has seen the initial pair.
                    if (iuwp_frame_marker) frameMarker("preview");
                    // Keep needsFrame set for a full-size redraw if held.
                    int result = iuwp_compose_windows(0, 1, 0);
                    if (iuwp_frame_marker) frameMarker(result ? "deferred" : "submitted");
                    return;
                }
                // Finish the same drag before the run loop spends a turn
                // laying out its intermediate position. Keep all other input
                // queued, including cancellation and the next batch of moves.
                if (event.key || event.pointer.phase != IUWP_POINTER_UP ||
                    event.pointer.id != finger) return;
                pending = 0;
            }
            double releaseStart = interactive && event.pointer.phase == IUWP_POINTER_UP ?
                                  CACurrentMediaTime() : 0;
            void *hit = !moves && event.pointer.phase == IUWP_POINTER_UP ? iuwp_touched_view() : 0;
            IuwpPointer delivery = event.pointer;
            if (hit && iuwp_web_tap(window, hit, delivery.x, delivery.y)) {
                // The DOM already received the click. End UIKit's contact
                // without generating a second activation.
                delivery.phase = IUWP_POINTER_CANCEL;
                hit = 0;
            }
            void *candidate = hit ? iuwp_selection_candidate(hit) : 0;
            if (iuwp_deliver_pointer(window, &delivery)) {
                contact = iuwp_active_touch_count() ? contact : 0;
                static const char failure[] = "iUWPUIKit pointer delivery failed\n";
                write(2, failure, sizeof failure - 1);
            } else if (event.pointer.phase == IUWP_POINTER_UP || event.pointer.phase == IUWP_POINTER_CANCEL) {
                if (candidate) iuwp_focus_selection(window, candidate);
                if (interactive && event.pointer.phase == IUWP_POINTER_UP) {
                    actionTime = releaseStart;
                    tapLayout = !moves;
                    TRACE("pointer up");
                    if (iuwp_frame_marker) frameMarker("released");
                    followups = 2;
                    // A tap needs another run-loop turn for UIKit actions and layout.
                    if (moves < 2) CFRunLoopTimerSetNextFireDate(timer, CFAbsoluteTimeGetCurrent());
                }
                contact = iuwp_active_touch_count() ? contact : 0;
                needsFrame = 1;
                // A pan already updated the view. Start the first redraw
                // now, leaving the normal follow-ups for deceleration.
                if (!interactive || moves < 2 || event.pointer.phase != IUWP_POINTER_UP) return;
            } else {
                contact = window;
                // Let a queued UP reach UIKit before an expensive screenshot
                // turns a quick click into a long press on a slow host.
                if (event.pointer.phase == IUWP_POINTER_DOWN) {
                    if (interactive) {
                        // Match ioswine touch.c's 300 ms tap hold threshold.
                        // Keep polling for release even when a real mouse
                        // press spans multiple turns of the UIKit run loop.
                        holdUntil = CACurrentMediaTime() + .3;
                        TRACE("pointer down");
                        // Drain queued input on a separate turn without increasing idle polling.
                        if (iuwp_input_waiting() > 0)
                            CFRunLoopTimerSetNextFireDate(timer, CFAbsoluteTimeGetCurrent());
                    }
                    needsFrame = 1;
                    return;
                }
            }
        }
        double start = interactive ? CACurrentMediaTime() : CFAbsoluteTimeGetCurrent();
        if (contact && !status && start < panUntil && start < panLimit) return;
        panUntil = panLimit = 0;
        if (interactive && contact && !moves && start < holdUntil) return;
        if (!needsFrame && status <= 0) {
            if (start < nextRefresh) {
                if (!interactive || contact || followups) return;
                // Coalesce active pulses. Once quiet, present the settled
                // graph without waiting for the slow idle refresh deadline.
                double updated = graphUpdatedAt;
                _Bool changed = 0;
                if (nextModelCheck && start >= nextModelCheck && updated <= lastPaintStart) {
                    // A navigation action may finish on a later run-loop turn
                    // without another SwiftUI display-link pulse. Inspect the
                    // last accepted model on the normal focus-check cadence.
                    nextModelCheck = start + .1;
                    changed = iuwp_model_changed();
                    if (changed && iuwp_frame_marker) frameMarker("post-input-commit");
                }
                if (!changed && (updated <= lastPaintStart || start < updated + .1)) {
                    // The Mach source can advance this deadline at any
                    // point. Retain periodic scene and focus inspection
                    // even if the source disappears or a message is lost.
                    if (inputSource && updated <= lastPaintStart && !pending) {
                        double delay = nextRefresh - start;
                        if (delay > .1) delay = .1;
                        if (delay > 1. / 60)
                            CFRunLoopTimerSetNextFireDate(timer, CFAbsoluteTimeGetCurrent() + delay);
                    }
                    return;
                }
            }
            // A long deceleration must not postpone feedback indefinitely.
            if (start < scrollQuietAt && start < nextRefresh + .5) return;
        }
        scrollQuietAt = 0;
        const double motionBudget = 1.25;
        // Count time spent dispatching the action and laying out the new
        // page. Starting a fresh animation budget here on a slow run loop
        // would repeat the same settled page at reduced resolution.
        if (needsFrame && followups && !contact)
            motionUntil = (actionTime ? actionTime : start) + motionBudget;
        _Bool late = interactive && needsFrame && followups == 2 && !contact &&
                     actionTime && start >= motionUntil;
        _Bool motion = 0;
        _Bool sample = interactive && followups && !contact && start < motionUntil;
        // Retry next turn while the scene attaches or a transition starts.
        if (iuwp_frame_marker) frameMarker("compose");
        // Keep speculative work out of launch and immediate input feedback.
        iuwp_capture_edges = interactive && !needsFrame && !contact && followups < 2;
        // A non-animated wheel offset is already in the model. Submit it
        // at full scale, then inspect any resulting animations on refresh.
        // Always paint after one deferral, even if the next delta cancels.
        // An idle refresh can also become stale while UIKit lays out the list.
        // The queue only matches a wheel at the last consumed wheel position.
        _Bool yieldToWheel = !yieldedInput && !refilled && (wheel || iuwp_capture_edges);
        // On a slow software renderer, use the drag preview surface for
        // immediate feedback. The final follow-up always paints at full scale.
        _Bool preview = interactive && needsFrame && slowPaint && !late &&
                        !contact && !wheel && followups == 2;
        // A static window can take several seconds to rasterize. Only
        // coalesce idle work, never a pending input or SwiftUI update.
        _Bool quiet = interactive && !needsFrame && !contact && !status &&
                      !activationFrame && graphUpdatedAt <= lastPaintStart;
        iuwp_idle_skip_limit = quiet && !followups ? idleLimit : 0;
        // Reuse only after the action's first paint. The compositor must
        // still sample animation poses, scroll geometry and the IME caret.
        iuwp_cache_model = interactive && !activationFrame && !contact;
        iuwp_reuse_followup = quiet && followups && (slowPaint || followups == 1);
        iuwp_reused_model = 0;
        // A tap handler can occupy the main loop past the transition
        // deadline. Give its first layout one turn to publish the new tree
        // before paying for a slow full-size capture of the outgoing page.
        iuwp_defer_layout = late && slowPaint && tapLayout;
        tapLayout = 0;
        int result = iuwp_compose_windows(sample && !wheel ? &motion : 0, preview, yieldToWheel);
        iuwp_defer_layout = 0;
        iuwp_cache_model = iuwp_reuse_followup = 0;
        iuwp_idle_skip_limit = 0;
        iuwp_capture_edges = 0;
        if (result == IUWP_IDLE_UNCHANGED) {
            nextModelCheck = 0;
            nextRefresh = CACurrentMediaTime() + .5;
            if (iuwp_frame_marker) frameMarker("idle-unchanged");
            return;
        }
        if (result == IUWP_DEFER_INPUT) yieldedInput = 1;
        else if (!result) yieldedInput = 0;
        if (iuwp_frame_marker) frameMarker(result ? "deferred" : "submitted");
        if (result) return;
        lastPaintStart = start;
        actionTime = 0;
        _Bool wasFollowing = followups != 0;
        if (needsFrame) TRACE("frame submitted");
        else if (motion) TRACE("animation frame submitted");
        else if (followups) {
            TRACE("idle frame submitted after input");
            --followups;
        } else TRACE("idle frame submitted");
        needsFrame = 0;
        // Like ioswine's snapshot.c, sample briefly after a user action.
        // Bound that tail by frame count even on slow hosts.
        double finish = interactive ? CACurrentMediaTime() : CFAbsoluteTimeGetCurrent();
        double cost = finish - start;
        if (late) {
            // A late full model needs no immediate duplicate when painting
            // alone exceeded the budget. Graph changes still wake idle views.
            followups = cost < motionBudget ? 1 : 0;
            if (iuwp_frame_marker) frameMarker("late-model");
        }
        if (wasFollowing && !followups) {
            TRACE("input settled");
            if (iuwp_frame_marker) frameMarker("settled");
        }
        // When a preview alone consumed the motion budget, the next turn
        // should resolve the final model instead of repeating the preview.
        if (preview && followups == 2 && finish >= motionUntil) followups = 1;
        // Sending cached pixels doesn't estimate the next full paint.
        if (!preview && !motion && !iuwp_reused_model) slowPaint = cost > .1;
        // Never skip the second frame after activation. The first scene
        // transaction can still be populating UIKit's window hierarchy.
        // At the half-second idle cadence even a 100 ms paint can block
        // the next tap. Recheck moderate-cost surfaces after four probes.
        if (activationFrame || preview || motion) idleLimit = 0;
        else if (!iuwp_reused_model) idleLimit = cost > .5 ? 60 : slowPaint ? 4 : 0;
        // A scripted capture has a finite frame budget. Count render time
        // toward its half-second interval instead of adding idle backoff.
        double delay = (wheel || followups == 2) ? .1 : followups ? .35 : .5 + 4 * cost;
        if (!interactive) delay = cost < .5 ? .5 - cost : 0;
        // Allow one early redraw after a slow interaction. Do not turn
        // recurring background commits into a continuous paint loop.
        nextModelCheck = interactive && wasFollowing && !followups && !contact &&
                         !preview && !motion && slowPaint ? finish + .1 : 0;
        // A sampled frame never consumes a final refresh. Always allow a
        // model frame after the animation settles or sampling times out.
        // The first layout includes cold font and scene setup. Do not use
        // its cost to throttle the next transaction: UIKit may only populate
        // text and other deferred views after returning to the main loop.
        nextRefresh = (motion || activationFrame || (preview && finish >= motionUntil)) ? finish : finish + delay;
        activationFrame = 0;
    }
}

typedef struct __CFMachPort *CFMachPortRef;
typedef struct __CFRunLoopSource *CFRunLoopSourceRef;
typedef struct {
    long version;
    void *info;
    const void *(*retain)(const void *);
    void (*release)(const void *);
    CFStringRef (*copyDescription)(const void *);
} InputContext;
extern CFMachPortRef CFMachPortCreate(CFAllocatorRef,
    void (*)(CFMachPortRef, void *, long, void *), InputContext *, unsigned char *);
extern uint32_t CFMachPortGetPort(CFMachPortRef);
extern void CFMachPortInvalidate(CFMachPortRef);
extern CFRunLoopSourceRef CFMachPortCreateRunLoopSource(CFAllocatorRef, CFMachPortRef, long);
extern void CFRunLoopAddSource(CFRunLoopRef, CFRunLoopSourceRef, CFStringRef);

static void inputReady(CFMachPortRef port, void *message, long size, void *info) {
    (void)port;
    if (size < 24 || ((const uint32_t *)message)[5] != IUWP_INPUT_READY) return;
    // Never deliver a touch from a nested run loop or from the Mach
    // callback. Advance the same timer that owns contact and key state.
    CFRunLoopTimerSetNextFireDate(info, CFAbsoluteTimeGetCurrent());
    if (iuwp_frame_marker) frameMarker("input-ready");
}

static _Bool installInputSource(CFRunLoopTimerRef timer) {
    InputContext context = {.info = timer};
    CFMachPortRef port = CFMachPortCreate(0, inputReady, &context, 0);
    if (!port) return 0;
    CFRunLoopSourceRef source = CFMachPortCreateRunLoopSource(0, port, 0);
    uint32_t name = CFMachPortGetPort(port);
    _Bool installed = source && name && !iuwp_watch_input(name);
    if (installed) {
        CFRunLoopAddSource(CFRunLoopGetMain(), source, kCFRunLoopCommonModes);
        TRACE("input source installed");
    } else CFMachPortInvalidate(port);
    if (source) CFRelease(source);
    CFRelease(port);
    return installed;
}

@interface IUWPDisplayObserver : NSObject
+ (void)activated:(id)notification;
+ (void)enteredBackground:(id)notification;
@end
@implementation IUWPDisplayObserver
+ (void)enteredBackground:(id)notification {
    TRACE("background");
    background = 1;
    followups = 0;
    scrollQuietAt = 0;
}
+ (void)activated:(id)notification {
    static CFRunLoopTimerRef timer;
    TRACE("active");
    iuwp_install_photos(trace);
    iuwp_install_webkit(trace);
    background = 0;
    terminateAfter = 0;
    nextPreferenceCheck = 0;
    needsFrame = 1;
    activationFrame = interactive;
    if (timer) return;
    timer = CFRunLoopTimerCreate(0, CFAbsoluteTimeGetCurrent(), interactive ? 1. / 60 : 1. / 30,
                                 0, 0, tick, 0);
    if (!timer) {
        TRACE("timer creation failed");
        return;
    }
    // UIKit switches to tracking mode when a scroll view takes the drag.
    // The input timer must still deliver the release in that mode.
    CFRunLoopAddTimer(CFRunLoopGetMain(), timer, kCFRunLoopCommonModes);
    if (interactive) inputSource = installInputSource(timer);
    CFRelease(timer); // Owned by the main loop.
}
@end

// Based on ioswine 6abc931e snapshot.c's renders_locally_install. UIKit
// creates real local CAContexts even if SwiftUI supplies its own principal.
static _Bool applicationRendersLocally(id application, SEL selector) {
    (void)application;
    (void)selector;
    return 1;
}

static void installLocalRendering(void) {
    Class application = objc_getClass("UIApplication");
    void *method = application ? class_getClassMethod(application, @selector(rendersLocally)) : 0;
    if (method) method_setImplementation(method, applicationRendersLocally);
    Class process = objc_getClass("RBSProcessHandle");
    method = process ? class_getClassMethod(process, @selector(currentProcess)) : 0;
    if (method && class_getInstanceMethod(process, @selector(pid)))
        originalCurrentProcess = method_setImplementation(method, currentApplicationProcess);
}

__attribute__((constructor))
static void observeApplication(void) {
    const char *value = getenv("IUWP_TRACE");
    trace = value && !strcmp(value, "1");
    value = getenv("IUWP_FRAME_TIMING");
    if (value && !strcmp(value, "1")) {
        iuwp_frame_marker = frameMarker;
        frameMarker("loaded");
    }
    value = getenv("IUWP_INTERACTIVE");
    interactive = value && !strcmp(value, "1");
    if (interactive) {
        iuwp_list_hint = iuwp_list_bounds;
        iuwp_ime_caret_hint = iuwp_ime_caret_rect;
    }
    TRACE("loaded");
    @autoreleasepool {
        installLocalRendering();
        void *vendor = class_getInstanceMethod(objc_getClass("UIDevice"), @selector(identifierForVendor));
        if (vendor) originalVendorID = method_setImplementation(vendor, vendorID);
        iuwp_install_audio(trace);
        iuwp_install_display_clock(trace);
        iuwp_install_photos(trace);
        iuwp_install_webkit(trace);
        iuwp_install_groups();
        NSNotificationCenter *center = [objc_getClass("NSNotificationCenter") defaultCenter];
        [center addObserver:[IUWPDisplayObserver class] selector:@selector(activated:)
                       name:UIApplicationDidBecomeActiveNotification object:0];
        [center addObserver:[IUWPDisplayObserver class] selector:@selector(enteredBackground:)
                       name:UIApplicationDidEnterBackgroundNotification object:0];
    }
}
