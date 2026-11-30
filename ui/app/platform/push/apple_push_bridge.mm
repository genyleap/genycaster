// Apple native lifecycle boundary. No provider/account credentials or QML.
#include "apple_push_bridge.hpp"
#include "receiver_policy.hpp"
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QMetaObject>
#include <TargetConditionals.h>
#import <Foundation/Foundation.h>
#import <UserNotifications/UserNotifications.h>
#import <objc/runtime.h>
#if TARGET_OS_IPHONE
#import <UIKit/UIKit.h>
#else
#import <AppKit/AppKit.h>
#endif
#include <utility>

namespace genycaster::push::apple {
namespace {
using Wake=ApplePushBridge::Wake;
constexpr auto now=[] { return ReceiverPolicy::Clock::now(); };
NSString* const bindingKey=@"GenycasterPushSubscriptionV1";
struct State {
    ReceiverPolicy policy;
    ReceiverPolicy::Generation generation{};
    QPointer<ApplePushBridge> receiver;
    std::function<void(Wake)> callback;
    QString activation;
    QString token;
    bool installed{};
    bool allowed{};
    bool rotate{true};
};
State& state()
{
    static State value;
    return value;
}
QString string(id value)
{
    return [value isKindOfClass:NSString.class]?QString::fromNSString((NSString*)value):QString{};
}
QString binding()
{
    return string([NSUserDefaults.standardUserDefaults stringForKey:bindingKey]);
}
void wake(Wake reason)
{
    auto& s=state();
    if(s.receiver&&s.callback){
        auto callback=s.callback;
        QMetaObject::invokeMethod(s.receiver.data(),[callback=std::move(callback),reason]{callback(reason);},Qt::QueuedConnection);
    }
}
bool allowed(UNNotificationSettings* settings)
{
    return settings.authorizationStatus==UNAuthorizationStatusAuthorized
        ||settings.authorizationStatus==UNAuthorizationStatusProvisional;
}
void complete(ReceiverPolicy::Generation generation,TokenStatus status,const QString& token={})
{
    auto& s=state();
    s.policy.complete(generation,status,token.toStdString(),0,now());
    wake(Wake::progress);
}
void registerToken(ReceiverPolicy::Generation generation)
{
    auto& s=state();
    if(!s.policy.isCurrent(generation))return;
#if TARGET_OS_IPHONE
    [UIApplication.sharedApplication registerForRemoteNotifications];
#else
    [NSApplication.sharedApplication registerForRemoteNotifications];
#endif
}
void registered(id,SEL,id,NSData* bytes)
{
    auto& s=state();
    if(bytes.length<16||bytes.length>128){
        if(s.policy.isCurrent(s.generation))complete(s.generation,TokenStatus::failed);
        return;
    }
    const auto token=QString::fromLatin1(QByteArray(static_cast<const char*>(bytes.bytes),
        static_cast<qsizetype>(bytes.length)).toHex());
    if(s.policy.isCurrent(s.generation)){
        s.token=token;
        complete(s.generation,TokenStatus::success,token);
    }else if(!binding().isEmpty()&&s.token!=token){
        s.token=token;s.rotate=true;wake(Wake::rotation);
    }
}
void registrationFailed(id,SEL,id,NSError*)
{
    auto& s=state();
    if(s.policy.isCurrent(s.generation))complete(s.generation,TokenStatus::failed);
}
struct Envelope { QString version,kind,subscription,event; };
Envelope decode(NSDictionary* userInfo)
{
    id raw=userInfo[@"version"];
    const auto version=[raw isKindOfClass:NSNumber.class]?string([(NSNumber*)raw stringValue]):QString{};
    return {version,string(userInfo[@"kind"]),string(userInfo[@"subscriptionId"]),string(userInfo[@"eventId"])};
}
Disposition receive(const Envelope& value)
{
    auto& s=state();
    const auto disposition=s.policy.receive(value.version.toStdString(),value.kind.toStdString(),
        value.subscription.toStdString(),value.event.toStdString(),binding().toStdString(),{},s.allowed,now());
    if(disposition==Disposition::proof)wake(Wake::progress);
    return disposition;
}
void activation(const Envelope& value)
{
    auto& s=state();
    // Never pass verification secrets to the activation/routing path.
    if(value.event.startsWith(QStringLiteral("prove:"))){receive(value);return;}
    if(value.kind!=QStringLiteral("inbox-wake")||
       (value.version!=QStringLiteral("1")&&value.version!=QStringLiteral("2"))||
       (value.version==QStringLiteral("2")&&!eventId(value.event.toStdString()))||
       (value.version==QStringLiteral("1")&&!value.event.isEmpty())||
       !activationAllowed(value.subscription.toStdString(),value.event.toStdString(),binding().toStdString()))return;
    s.activation=QString::fromUtf8(QJsonDocument(QJsonObject{
        {QStringLiteral("subscriptionId"),value.subscription},{QStringLiteral("eventId"),value.event}
    }).toJson(QJsonDocument::Compact));
    wake(Wake::activation);
}
} // namespace
} // namespace genycaster::push::apple

@interface GenycasterNotificationDelegate : NSObject<UNUserNotificationCenterDelegate>
@end
@implementation GenycasterNotificationDelegate
- (void)userNotificationCenter:(UNUserNotificationCenter*)center
       willPresentNotification:(UNNotification*)notification
         withCompletionHandler:(void (^)(UNNotificationPresentationOptions))completionHandler
{
    Q_UNUSED(center);
    // Native callbacks may arrive on an arbitrary queue. Serialize policy
    // mutations on the main thread, and complete each system callback once.
    dispatch_async(dispatch_get_main_queue(), ^{
        const auto value=genycaster::push::apple::decode(notification.request.content.userInfo);
        const auto disposition=genycaster::push::apple::receive(value);
        completionHandler(disposition==genycaster::push::Disposition::notify
            ? UNNotificationPresentationOptionBanner|UNNotificationPresentationOptionList
            : UNNotificationPresentationOptions(0));
    });
}
- (void)userNotificationCenter:(UNUserNotificationCenter*)center
 didReceiveNotificationResponse:(UNNotificationResponse*)response
         withCompletionHandler:(void (^)(void))completionHandler
{
    Q_UNUSED(center);
    dispatch_async(dispatch_get_main_queue(), ^{
        if([response.actionIdentifier isEqualToString:UNNotificationDefaultActionIdentifier])
            genycaster::push::apple::activation(genycaster::push::apple::decode(response.notification.request.content.userInfo));
        completionHandler();
    });
}
@end

namespace genycaster::push {
namespace {
using namespace apple;
GenycasterNotificationDelegate* notificationDelegate;
}
void ApplePushBridge::install()
{
#if TARGET_OS_SIMULATOR
    return; // Simulator is not evidence of provisioned device APNs.
#else
    auto& s=state();
    if(s.installed)return;
#if TARGET_OS_IPHONE
    id delegate=UIApplication.sharedApplication.delegate;
    NSString* expected=@"QIOSApplicationDelegate";
#else
    id delegate=NSApplication.sharedApplication.delegate;
    NSString* expected=@"QCocoaApplicationDelegate";
#endif
    auto* center=UNUserNotificationCenter.currentNotificationCenter;
    if(!delegate||![NSStringFromClass([delegate class]) isEqualToString:expected]||center.delegate)return;
    const SEL success=@selector(application:didRegisterForRemoteNotificationsWithDeviceToken:);
    const SEL failure=@selector(application:didFailToRegisterForRemoteNotificationsWithError:);
    // Add only previously absent callbacks to the known Qt delegate.
    // Never swizzle or replace an existing Qt/application implementation.
    if([delegate respondsToSelector:success]||[delegate respondsToSelector:failure])return;
    Class cls=object_getClass(delegate);
    if(!class_addMethod(cls,success,reinterpret_cast<IMP>(registered),"v@:@@")||
       !class_addMethod(cls,failure,reinterpret_cast<IMP>(registrationFailed),"v@:@@"))return;
    notificationDelegate=[GenycasterNotificationDelegate new];
    center.delegate=notificationDelegate;
    s.installed=true;
    [center getNotificationSettingsWithCompletionHandler:^(UNNotificationSettings* settings){
        dispatch_async(dispatch_get_main_queue(), ^{
            auto& current=state();
            current.allowed=allowed(settings);
            wake(Wake::rotation);
        });
    }];
#endif
}
ApplePushBridge::ApplePushBridge(std::function<void(Wake)> callback)
{
    install();
    auto& s=state();s.receiver=this;s.callback=std::move(callback);
}
ApplePushBridge::~ApplePushBridge()
{
    auto& s=state();s.receiver=nullptr;s.callback={};s.policy.cancel();
}
bool ApplePushBridge::available()
{
    return state().installed&&UNUserNotificationCenter.currentNotificationCenter.delegate==notificationDelegate;
}
bool ApplePushBridge::permitted()
{
    if(!available())return false;
    // Refresh asynchronously on resume; do not block the GUI for OS settings.
    [UNUserNotificationCenter.currentNotificationCenter getNotificationSettingsWithCompletionHandler:^(UNNotificationSettings* settings){
        dispatch_async(dispatch_get_main_queue(), ^{
            auto& s=state();
            const bool value=allowed(settings);
            if(s.allowed!=value){s.allowed=value;wake(Wake::rotation);}
        });
    }];
    return state().allowed;
}
bool ApplePushBridge::rotationPending() { return state().rotate; }
QString ApplePushBridge::binding() { return apple::binding(); }
bool ApplePushBridge::acquire(bool requestPermission)
{
    if(!available())return false;
    auto& s=state();
    const auto generation=s.policy.begin();s.generation=generation;
    auto* center=UNUserNotificationCenter.currentNotificationCenter;
    if(requestPermission){
        [center requestAuthorizationWithOptions:UNAuthorizationOptionAlert
            completionHandler:^(BOOL granted,NSError* error){
                dispatch_async(dispatch_get_main_queue(), ^{
                    auto& current=state();
                    if(!current.policy.isCurrent(generation))return;
                    current.allowed=granted&&!error;
                    if(!current.allowed)complete(generation,error?TokenStatus::failed:TokenStatus::denied);
                    else registerToken(generation);
                });
            }];
    }else{
        [center getNotificationSettingsWithCompletionHandler:^(UNNotificationSettings* settings){
            dispatch_async(dispatch_get_main_queue(), ^{
                auto& current=state();
                if(!current.policy.isCurrent(generation))return;
                current.allowed=allowed(settings);
                if(!current.allowed)complete(generation,TokenStatus::denied);
                else registerToken(generation);
            });
        }];
    }
    return true;
}
QString ApplePushBridge::takeToken() { return QString::fromStdString(state().policy.takeToken()); }
QString ApplePushBridge::takeProof(const QString& id) { return QString::fromStdString(state().policy.takeProof(id.toStdString(),now())); }
QString ApplePushBridge::takeActivation() { return std::exchange(state().activation,{}); }
bool ApplePushBridge::bind(const QString& id)
{
    auto& s=state();
    if(!s.allowed||s.policy.bindingRotation(id.toStdString(),now())<0)return false;
    [NSUserDefaults.standardUserDefaults setObject:id.toNSString() forKey:bindingKey];
    s.rotate=false;
    return binding()==id;
}
void ApplePushBridge::cancelAcquisition() { state().policy.cancel(); }
void ApplePushBridge::clear()
{
    auto& s=state();s.policy.cancel();s.activation.clear();s.token.clear();s.rotate=true;
    [NSUserDefaults.standardUserDefaults removeObjectForKey:bindingKey];
    auto* center=UNUserNotificationCenter.currentNotificationCenter;
    [center removeAllDeliveredNotifications];
    [center removeAllPendingNotificationRequests];
#if TARGET_OS_IPHONE
    [UIApplication.sharedApplication unregisterForRemoteNotifications];
#else
    [NSApplication.sharedApplication unregisterForRemoteNotifications];
#endif
}
}
