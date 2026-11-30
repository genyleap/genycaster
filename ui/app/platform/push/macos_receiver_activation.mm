#include "macos_receiver_activation.hpp"
#import <AppKit/AppKit.h>
#import <CoreServices/CoreServices.h>
#include <utility>

namespace {
std::function<void()> reopenReceiver;
}
@interface GenycasterReceiverReopenHandler : NSObject
- (void)handleReopen:(NSAppleEventDescriptor*)event withReplyEvent:(NSAppleEventDescriptor*)reply;
@end
@implementation GenycasterReceiverReopenHandler
- (void)handleReopen:(NSAppleEventDescriptor*)event withReplyEvent:(NSAppleEventDescriptor*)reply
{
    (void)event;
    (void)reply;
    if(reopenReceiver)reopenReceiver();
}
@end

namespace {
GenycasterReceiverReopenHandler* reopenHandler = nil;
}
namespace genycaster::push {
bool configureMacReceiverActivation() noexcept
{
    @autoreleasepool {
        // Keep the main bundle identity for notifications. Change only this process.
        NSApplication* app = NSApplication.sharedApplication;
        if (app.activationPolicy == NSApplicationActivationPolicyAccessory) return true;
        return [app setActivationPolicy:NSApplicationActivationPolicyAccessory]
            && app.activationPolicy == NSApplicationActivationPolicyAccessory;
    }
}
bool macReceiverDockHidden() noexcept
{
    return NSApplication.sharedApplication.activationPolicy == NSApplicationActivationPolicyAccessory;
}
void installMacReceiverReopen(std::function<void()> reopen)
{
    if(reopenHandler)return;
    reopenReceiver=std::move(reopen);
    reopenHandler=[[GenycasterReceiverReopenHandler alloc] init];
    // This is the windowless companion only. Do not replace Qt's delegate,
    // URL handling, application termination, or any event in the GUI process.
    [NSAppleEventManager.sharedAppleEventManager setEventHandler:reopenHandler
        andSelector:@selector(handleReopen:withReplyEvent:)
        forEventClass:kCoreEventClass andEventID:kAEReopenApplication];
}
void removeMacReceiverReopen() noexcept
{
    if(!reopenHandler)return;
    [NSAppleEventManager.sharedAppleEventManager removeEventHandlerForEventClass:kCoreEventClass
        andEventID:kAEReopenApplication];
    reopenReceiver={};
#if !__has_feature(objc_arc)
    [reopenHandler release];
#endif
    reopenHandler=nil;
}
}
