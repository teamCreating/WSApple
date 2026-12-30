// An application delegate owns the window without a scene manifest.
#import "../../third_party/ioswine/TapLamp/UIKitAPI.h"

@interface UIWindow (Legacy)
- (BOOL)isKeyWindow;
- (UIWindowScene *)windowScene;
@end

@interface LegacyDelegate : UIResponder <UIApplicationDelegate>
@property(nonatomic, strong) UIWindow *window;
@end

@implementation LegacyDelegate
- (BOOL)application:(id)application didFinishLaunchingWithOptions:(id)options {
    self.window = [UIWindow new];
    UIButton *button = [UIButton buttonWithType:UIButtonTypeCustom];
    button.backgroundColor = [UIColor blueColor];
    [button addTarget:self action:@selector(tapped:) forControlEvents:UIControlEventTouchUpInside];
    self.window.rootViewController = [UIViewController new];
    self.window.rootViewController.view = button;
    [self.window makeKeyAndVisible];
    return 1;
}
- (void)tapped:(UIButton *)button {
    if (self.window.windowScene && self.window.isKeyWindow)
        button.backgroundColor = [UIColor greenColor];
}
@end

int main(int argc, char **argv) {
    @autoreleasepool { return UIApplicationMain(argc, argv, nil, @"LegacyDelegate"); }
}
