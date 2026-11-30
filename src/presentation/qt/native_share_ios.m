/* iOS native share sheet. C ABI keeps UIKit outside the C++26 boundary. */
#import <UIKit/UIKit.h>
#include <stdbool.h>

bool genycaster_ios_share_url(const char* url);

bool genycaster_ios_share_url(const char* url)
{
    if (!url || !NSThread.isMainThread) return false;
    NSURL* destination = [NSURL URLWithString:[NSString stringWithUTF8String:url]];
    if (!destination || ![destination.scheme.lowercaseString isEqualToString:@"https"]
        || !destination.host.length || destination.user.length || destination.password.length)
        return false;

    UIWindow* activeWindow = nil;
    for (UIScene* scene in UIApplication.sharedApplication.connectedScenes) {
        if (![scene isKindOfClass:UIWindowScene.class]
            || scene.activationState != UISceneActivationStateForegroundActive) continue;
        for (UIWindow* window in ((UIWindowScene*)scene).windows) {
            if (window.isKeyWindow) { activeWindow = window; break; }
        }
        if (activeWindow) break;
    }
    if (!activeWindow && UIApplication.sharedApplication.connectedScenes.count == 0) {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        activeWindow = UIApplication.sharedApplication.keyWindow;
#pragma clang diagnostic pop
    }
    UIViewController* presenter = activeWindow.rootViewController;
    while (presenter.presentedViewController && !presenter.presentedViewController.isBeingDismissed)
        presenter = presenter.presentedViewController;
    if (!presenter || !presenter.view.window || presenter.isBeingDismissed
        || [presenter isKindOfClass:UIActivityViewController.class]) return false;

    UIActivityViewController* activity = [[UIActivityViewController alloc]
        initWithActivityItems:@[destination] applicationActivities:nil];
    UIPopoverPresentationController* popover = activity.popoverPresentationController;
    if (popover) {
        popover.sourceView = presenter.view;
        CGRect bounds = presenter.view.bounds;
        popover.sourceRect = CGRectMake(CGRectGetMidX(bounds), CGRectGetMidY(bounds), 1, 1);
        popover.permittedArrowDirections = 0;
    }
    [presenter presentViewController:activity animated:YES completion:nil];
    return true;
}
