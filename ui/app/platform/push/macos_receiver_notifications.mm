#include "macos_receiver_notifications.hpp"
#import <Foundation/Foundation.h>
#import <UserNotifications/UserNotifications.h>
#include <QDebug>
#include <utility>

namespace {
NSString* const prefix = @"genycaster.desktop-session.";
std::function<void(QJsonObject)> activation;
QString fromString(id value)
{
    return [value isKindOfClass:NSString.class] ? QString::fromNSString((NSString*)value) : QString{};
}
bool owned(NSString* identifier)
{
    return [identifier hasPrefix:prefix];
}
}
@interface GenycasterSessionNotificationDelegate : NSObject<UNUserNotificationCenterDelegate>
@end
@implementation GenycasterSessionNotificationDelegate
- (void)userNotificationCenter:(UNUserNotificationCenter*)center
       willPresentNotification:(UNNotification*)notification
         withCompletionHandler:(void (^)(UNNotificationPresentationOptions))completion
{
    (void)center;
    completion(owned(notification.request.identifier)
        ? UNNotificationPresentationOptionBanner | UNNotificationPresentationOptionList
        : UNNotificationPresentationOptions(0));
}
- (void)userNotificationCenter:(UNUserNotificationCenter*)center
 didReceiveNotificationResponse:(UNNotificationResponse*)response
         withCompletionHandler:(void (^)(void))completion
{
    (void)center;
    dispatch_async(dispatch_get_main_queue(), ^{
        UNNotificationRequest* request = response.notification.request;
        if (owned(request.identifier)
                && [response.actionIdentifier isEqualToString:UNNotificationDefaultActionIdentifier]
                && activation) {
            NSDictionary* info = request.content.userInfo;
            activation(QJsonObject{
                {QStringLiteral("subscriptionId"),fromString(info[@"subscriptionId"])},
                {QStringLiteral("eventId"),fromString(info[@"eventId"])}});
        }
        completion();
    });
}
@end

namespace genycaster::push {
namespace {
GenycasterSessionNotificationDelegate* delegate = nil;
NSString* notificationId(const QString& event)
{
    return [prefix stringByAppendingString:event.toNSString()];
}
}
bool installMacReceiverNotifications(std::function<void(QJsonObject)> activate)
{
    // A raw, unbundled executable does not have a Notification Center identity.
    if (!NSBundle.mainBundle.bundleIdentifier.length) {
        qWarning("Genycaster: missing Notification Center bundle identity");
        return false;
    }
    auto* center=UNUserNotificationCenter.currentNotificationCenter;
    if (!center || (center.delegate && center.delegate != delegate)) {
        qWarning("Genycaster: Notification Center unavailable or delegate already owned");
        return false;
    }
    activation=std::move(activate);
    if (!delegate) delegate=[GenycasterSessionNotificationDelegate new];
    center.delegate=delegate;
    return true;
}
void removeMacReceiverNotifications() noexcept
{
    activation={};
    if (!delegate) return;
    auto* center=UNUserNotificationCenter.currentNotificationCenter;
    if (center.delegate==delegate) center.delegate=nil;
#if !__has_feature(objc_arc)
    [delegate release];
#endif
    delegate=nil;
}
void clearMacReceiverNotifications(const QString& event, std::function<void()> completed)
{
    if (!NSBundle.mainBundle.bundleIdentifier.length) {
        if (completed) completed();
        return;
    }
    auto* center=UNUserNotificationCenter.currentNotificationCenter;
    if (!event.isEmpty()) {
        NSArray<NSString*>* ids=@[notificationId(event)];
        [center removePendingNotificationRequestsWithIdentifiers:ids];
        [center removeDeliveredNotificationsWithIdentifiers:ids];
        if (completed) completed();
        return;
    }
    // Never clear unrelated APNs or other app notifications.
    [center getPendingNotificationRequestsWithCompletionHandler:^(NSArray<UNNotificationRequest*>* requests){
        NSMutableArray<NSString*>* ids=[NSMutableArray array];
        for (UNNotificationRequest* request in requests)
            if (owned(request.identifier)) [ids addObject:request.identifier];
        [center removePendingNotificationRequestsWithIdentifiers:ids];
        [center getDeliveredNotificationsWithCompletionHandler:^(NSArray<UNNotification*>* notifications){
            NSMutableArray<NSString*>* delivered=[NSMutableArray array];
            for (UNNotification* item in notifications)
                if (owned(item.request.identifier)) [delivered addObject:item.request.identifier];
            [center removeDeliveredNotificationsWithIdentifiers:delivered];
            if (completed) dispatch_async(dispatch_get_main_queue(), ^{ completed(); });
        }];
    }];
}
void showMacReceiverNotification(const QJsonObject& receipt, const QString& title,
                                 const QString& body, const QString& attachmentPath,
                                 std::function<bool()> stillAllowed,
                                 std::function<void(bool)> completed)
{
    if (!delegate || !stillAllowed()) { completed(false); return; }
    auto* center=UNUserNotificationCenter.currentNotificationCenter;
    const auto event=receipt.value(QStringLiteral("eventId")).toString();
    auto deliver=[center,receipt,title,body,attachmentPath,event,stillAllowed,completed](bool allowed){
        if (!allowed || !stillAllowed()) { completed(false); return; }
        @autoreleasepool {
            auto* content=[UNMutableNotificationContent new];
            content.title=title.toNSString();
            content.body=body.toNSString();
            content.threadIdentifier=@"genycaster.activity";
            // The receipt contains only opaque IDs, never a preview capability
            // or the account session bearer token.
            content.userInfo=@{
                @"subscriptionId":receipt.value(QStringLiteral("subscriptionId")).toString().toNSString(),
                @"eventId":event.toNSString()
            };
            if (!attachmentPath.isEmpty()) {
                NSError* attachmentError=nil;
                auto* attachment=[UNNotificationAttachment attachmentWithIdentifier:@"actor-avatar"
                    URL:[NSURL fileURLWithPath:attachmentPath.toNSString()] options:nil error:&attachmentError];
                if (attachment) content.attachments=@[attachment];
            }
            auto* request=[UNNotificationRequest requestWithIdentifier:notificationId(event)
                content:content trigger:nil];
            [center addNotificationRequest:request withCompletionHandler:^(NSError* error){
                dispatch_async(dispatch_get_main_queue(), ^{
                    if (error) qWarning()<<"Genycaster notification center rejected request; code"<<error.code;
                    const bool current=stillAllowed();
                    if (!current) clearMacReceiverNotifications(event);
                    completed(!error && current);
                });
            }];
#if !__has_feature(objc_arc)
            [content release];
#endif
        }
    };
    // Push was explicitly enabled by the user. Respect any system denial;
    // never use a tray fallback to bypass it.
    [center getNotificationSettingsWithCompletionHandler:^(UNNotificationSettings* settings){
        dispatch_async(dispatch_get_main_queue(), ^{
            if (!stillAllowed()) { completed(false); return; }
            if (!settings) { qWarning("Genycaster: notification settings unavailable"); completed(false); return; }
            if (settings.authorizationStatus == UNAuthorizationStatusDenied) {
                qWarning("Genycaster: macOS notification authorization denied");
            }
            if (settings.authorizationStatus == UNAuthorizationStatusNotDetermined) {
                [center requestAuthorizationWithOptions:UNAuthorizationOptionAlert
                    completionHandler:^(BOOL granted,NSError* error){
                        dispatch_async(dispatch_get_main_queue(), ^{ deliver(granted && !error); });
                    }];
            } else {
                deliver(settings.authorizationStatus == UNAuthorizationStatusAuthorized
                    || settings.authorizationStatus == UNAuthorizationStatusProvisional);
            }
        });
    }];
}
}
