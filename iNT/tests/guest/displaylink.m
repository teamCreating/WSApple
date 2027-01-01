// Exercise public display links using both supported callback signatures.
#import "../../third_party/ioswine/TapLamp/UIKitAPI.h"
extern int puts(const char *), fflush(void *);
extern Class objc_allocateClassPair(Class, const char *, unsigned long);
extern void objc_registerClassPair(Class);
extern Class object_getClass(id);
extern Class object_setClass(id, Class);
extern NSString *const NSDefaultRunLoopMode;
@interface NSRunLoop : NSObject
+ (instancetype)mainRunLoop;
@end
@interface CADisplayLink : NSObject
+ (instancetype)displayLinkWithTarget:(id)target selector:(SEL)selector;
- (void)addToRunLoop:(NSRunLoop *)loop forMode:(NSString *)mode;
- (void)removeFromRunLoop:(NSRunLoop *)loop forMode:(NSString *)mode;
- (void)invalidate;
@property(nonatomic) BOOL paused;
@property(nonatomic) long preferredFramesPerSecond;
@property(nonatomic, readonly) double timestamp, targetTimestamp, duration;
@end

@interface LinkDelegate : UIResponder <UIApplicationDelegate>
@end
@implementation LinkDelegate
@end
@interface ProbeSceneDelegate : UIResponder <UIWindowSceneDelegate> {
    CADisplayLink *driver, *client;
    unsigned ticks, frames, resumeAt;
    double last;
    BOOL failed;
}
@property(nonatomic, strong) UIWindow *window;
@end
@implementation ProbeSceneDelegate
- (void)advance {
    ++ticks;
    if (ticks == 3) client.paused = NO;
    if (ticks == resumeAt) [client addToRunLoop:[NSRunLoop mainRunLoop] forMode:NSDefaultRunLoopMode];
    // A full-rate link can run many turns before the 30 Hz client fires.
    // Allow that client to finish even when the driver has no rate limit.
    if (ticks >= 18 && frames >= 2) {
        [driver invalidate];
        if (frames == 2 && !failed) {
            self.window.rootViewController.view.backgroundColor = [UIColor greenColor];
            puts("display link completed");
        } else puts("display link failed");
        fflush(0);
    }
}
- (void)paint:(CADisplayLink *)link {
    double span = link.targetTimestamp - link.timestamp;
    if (link != client || link.timestamp <= last || !(link.duration > 0) ||
        !(span > .032 && span < .035) || ticks < 3) failed = 1;
    last = link.timestamp;
    if (++frames == 1) {
        [link removeFromRunLoop:[NSRunLoop mainRunLoop] forMode:NSDefaultRunLoopMode];
        resumeAt = ticks + 6;
    } else {
        if (ticks < resumeAt || frames != 2) failed = 1;
        [link invalidate];
    }
}
- (void)scene:(UIScene *)scene willConnectToSession:(UISceneSession *)session
      options:(UISceneConnectionOptions *)options {
    self.window = [[UIWindow alloc] initWithWindowScene:(UIWindowScene *)scene];
    self.window.rootViewController = [UIViewController new];
    self.window.rootViewController.view.backgroundColor = [UIColor blueColor];
    [self.window makeKeyAndVisible];
    driver = [CADisplayLink displayLinkWithTarget:self selector:@selector(advance)];
    // A runtime-generated delegate subclass inherits the app callback
    // without having an image of its own.
    Class proxy = objc_allocateClassPair(object_getClass(self), "DisplayProxy", 0);
    if (!proxy) return;
    objc_registerClassPair(proxy);
    object_setClass(self, proxy);
    client = [CADisplayLink displayLinkWithTarget:self selector:@selector(paint:)];
    client.paused = 1;
    client.preferredFramesPerSecond = 30;
    [driver addToRunLoop:[NSRunLoop mainRunLoop] forMode:NSDefaultRunLoopMode];
    [client addToRunLoop:[NSRunLoop mainRunLoop] forMode:NSDefaultRunLoopMode];
}
@end
int main(int argc, char **argv) {
    @autoreleasepool { return UIApplicationMain(argc, argv, nil, @"LinkDelegate"); }
}
