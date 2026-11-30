#include "macos_receiver_activation.hpp"
#import <AppKit/AppKit.h>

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
}
