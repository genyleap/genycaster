#include "android_push_bridge.hpp"
#include <QCoreApplication>
#include <QJniEnvironment>
#include <QJniObject>
#include <QMetaObject>
#include <mutex>
#include <utility>

namespace genycaster::push {
namespace {
constexpr auto java = "com/genyleap/genycaster/GenyPush";
std::mutex receiverMutex;
AndroidPushBridge* receiver{};
std::function<void(AndroidPushBridge::Wake)> receiverCallback;

// Queue only an enum from the Firebase thread. Destruction is serialized
// with enqueueing; Qt drops queued calls to destroyed objects.
void JNICALL nativeWakeQt(JNIEnv*, jclass, jint reason)
{
    if (reason < 0 || reason > 2) return;
    try {
        std::scoped_lock lock(receiverMutex);
        if (receiver)
            QMetaObject::invokeMethod(receiver, [callback=receiverCallback,reason] {
                if (callback) callback(static_cast<AndroidPushBridge::Wake>(reason));
            }, Qt::QueuedConnection);
    } catch (...) { /* Never unwind into the JVM. */ }
}
[[nodiscard]] QJniObject context() { return QNativeInterface::QAndroidApplication::context(); }
[[nodiscard]] bool contextBool(const char* method)
{
    const auto ctx=context();
    return ctx.isValid() && QJniObject::callStaticMethod<jboolean>(
        java,method,"(Landroid/content/Context;)Z",ctx.object());
}
[[nodiscard]] QString contextString(const char* method)
{
    const auto ctx=context();
    return ctx.isValid()?QJniObject::callStaticObjectMethod(
        java,method,"(Landroid/content/Context;)Ljava/lang/String;",ctx.object()).toString():QString{};
}
}
AndroidPushBridge::AndroidPushBridge(std::function<void(Wake)> onWake)
{
    QJniEnvironment env;
    const JNINativeMethod methods[] = {
        {const_cast<char*>("nativeWakeQt"),const_cast<char*>("(I)V"),reinterpret_cast<void*>(nativeWakeQt)}
    };
    if (!env.registerNativeMethods(java,methods,1)) return;
    {
        std::scoped_lock lock(receiverMutex);
        if (receiver) return;
        receiverCallback=std::move(onWake);
        receiver=this;
    }
    m_eventDriven=QJniObject::callStaticMethod<jboolean>(java,"setUiWakeEnabled","(Z)Z",jboolean(true));
    if (!m_eventDriven) {
        std::scoped_lock lock(receiverMutex);
        if (receiver==this) { receiver=nullptr; receiverCallback={}; }
    }
}
AndroidPushBridge::~AndroidPushBridge()
{
    // Never call Java while holding receiverMutex.
    {
        std::scoped_lock lock(receiverMutex);
        if (receiver==this) { receiver=nullptr; receiverCallback={}; }
    }
    if (m_eventDriven)
        QJniObject::callStaticMethod<jboolean>(java,"setUiWakeEnabled","(Z)Z",jboolean(false));
}
bool AndroidPushBridge::available() { return contextBool("available"); }
bool AndroidPushBridge::permitted() { return contextBool("permitted"); }
bool AndroidPushBridge::rotationPending() { return contextBool("rotationPending"); }
QString AndroidPushBridge::binding() { return contextString("binding"); }
QString AndroidPushBridge::takeActivation() { return contextString("takeActivation"); }
bool AndroidPushBridge::acquire(bool requestPermission)
{
    const auto ctx=context();
    return ctx.isValid() && QNativeInterface::QAndroidApplication::isActivityContext()
        && QJniObject::callStaticMethod<jboolean>(java,"acquire","(Landroid/app/Activity;Z)Z",
            ctx.object(),jboolean(requestPermission));
}
QString AndroidPushBridge::takeToken()
{
    return QJniObject::callStaticObjectMethod(java,"takeToken","()Ljava/lang/String;").toString();
}
QString AndroidPushBridge::takeProof(const QString& challenge)
{
    const auto id=QJniObject::fromString(challenge);
    return QJniObject::callStaticObjectMethod(java,"takeProof","(Ljava/lang/String;)Ljava/lang/String;",
        id.object<jstring>()).toString();
}
bool AndroidPushBridge::bind(const QString& id)
{
    const auto ctx=context(),value=QJniObject::fromString(id);
    return ctx.isValid() && QJniObject::callStaticMethod<jboolean>(
        java,"bind","(Landroid/content/Context;Ljava/lang/String;)Z",ctx.object(),value.object<jstring>());
}
void AndroidPushBridge::cancelAcquisition()
{
    QJniObject::callStaticMethod<void>(java,"cancelAcquisition","()V");
}
void AndroidPushBridge::setLanguage(const QString& language)
{
    const auto ctx=context(),tag=QJniObject::fromString(language);
    if(ctx.isValid())QJniObject::callStaticMethod<void>(java,"setLanguage",
        "(Landroid/content/Context;Ljava/lang/String;)V",ctx.object(),tag.object<jstring>());
}
void AndroidPushBridge::setUnreadCount(int count,qlonglong seenAt)
{
    const auto ctx=context();
    if(ctx.isValid())QJniObject::callStaticMethod<void>(java,"setUnreadCount",
        "(Landroid/content/Context;IJ)V",ctx.object(),jint(count),jlong(seenAt));
}
bool AndroidPushBridge::setPresentation(const QString& id,const QString& capability,const QString& origin)
{
    const auto ctx=context(),i=QJniObject::fromString(id),c=QJniObject::fromString(capability),o=QJniObject::fromString(origin);
    return ctx.isValid()&&QJniObject::callStaticMethod<jboolean>(java,"setPresentation",
        "(Landroid/content/Context;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)Z",
        ctx.object(),i.object<jstring>(),c.object<jstring>(),o.object<jstring>());
}
bool AndroidPushBridge::previewEnabled() { return contextBool("previewEnabled"); }
bool AndroidPushBridge::setPreview(const QString& id,const QString& capability,const QString& origin)
{
    const auto ctx=context(),i=QJniObject::fromString(id),c=QJniObject::fromString(capability),o=QJniObject::fromString(origin);
    return ctx.isValid()&&QJniObject::callStaticMethod<jboolean>(java,"setPreview",
        "(Landroid/content/Context;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)Z",
        ctx.object(),i.object<jstring>(),c.object<jstring>(),o.object<jstring>());
}
void AndroidPushBridge::clear()
{
    const auto ctx=context();
    if (ctx.isValid()) QJniObject::callStaticMethod<void>(java,"clear","(Landroid/content/Context;)V",ctx.object());
}
}
