// JNI-only entry points: callable from Firebase's headless Android service
// without loading Qt or starting the Genycaster application.
#include "receiver_policy.hpp"
#include <jni.h>

namespace {
using namespace genycaster::push;
ReceiverPolicy policy;
constexpr auto clockNow = [] { return ReceiverPolicy::Clock::now(); };

// All entry points are invoked under GenyPush.class's synchronized monitor.
// No JNI global references or Android Activity pointers survive the call.
[[nodiscard]] std::string fromJava(JNIEnv* env, jstring value, jsize maximum)
{
    if (!value) return {};
    if (env->GetStringLength(value) > maximum) return "\x01";
    const auto* bytes = env->GetStringUTFChars(value, nullptr);
    if (!bytes) return "\x01";
    struct Release final {
        JNIEnv* env;
        jstring value;
        const char* bytes;
        ~Release() { env->ReleaseStringUTFChars(value, bytes); }
    } release{env, value, bytes};
    return std::string(bytes);
}
[[nodiscard]] jstring toJava(JNIEnv* env, const std::string& value)
{
    return env->NewStringUTF(value.c_str());
}
} // namespace

extern "C" {
JNIEXPORT jlong JNICALL Java_com_genyleap_genycaster_GenyPush_nativeBegin(JNIEnv*, jclass)
{
    return policy.begin();
}
JNIEXPORT void JNICALL Java_com_genyleap_genycaster_GenyPush_nativeCancel(JNIEnv*, jclass)
{
    policy.cancel();
}
JNIEXPORT jboolean JNICALL Java_com_genyleap_genycaster_GenyPush_nativeCurrent(JNIEnv*, jclass, jlong generation)
{
    return policy.isCurrent(generation);
}
JNIEXPORT void JNICALL Java_com_genyleap_genycaster_GenyPush_nativeComplete(
    JNIEnv* env, jclass, jlong generation, jint status, jstring token, jlong rotation)
{
    try {
        policy.complete(generation, status == 0 ? TokenStatus::success : status == 1 ? TokenStatus::denied : TokenStatus::failed,
                        fromJava(env, token, 4096), rotation, clockNow());
    } catch (...) { policy.cancel(); }
}
JNIEXPORT jstring JNICALL Java_com_genyleap_genycaster_GenyPush_nativeTakeToken(JNIEnv* env, jclass)
{
    try { return toJava(env, policy.takeToken()); } catch (...) { return nullptr; }
}
JNIEXPORT jlong JNICALL Java_com_genyleap_genycaster_GenyPush_nativeBindingRotation(JNIEnv* env, jclass, jstring id)
{
    try { return policy.bindingRotation(fromJava(env, id, 36), clockNow()); } catch (...) { return -1; }
}
JNIEXPORT jint JNICALL Java_com_genyleap_genycaster_GenyPush_nativeReceive(
    JNIEnv* env, jclass, jstring version, jstring kind, jstring id, jstring event,
    jstring binding, jstring previous, jboolean permitted)
{
    try {
        return static_cast<jint>(policy.receive(fromJava(env, version, 1), fromJava(env, kind, 10),
            fromJava(env, id, 36), fromJava(env, event, 192), fromJava(env, binding, 36),
            fromJava(env, previous, 192), permitted == JNI_TRUE, clockNow()));
    } catch (...) { return static_cast<jint>(Disposition::ignore); }
}
JNIEXPORT jstring JNICALL Java_com_genyleap_genycaster_GenyPush_nativeTakeProof(JNIEnv* env, jclass, jstring id)
{
    try { return toJava(env, policy.takeProof(fromJava(env, id, 36), clockNow())); } catch (...) { return nullptr; }
}
JNIEXPORT jboolean JNICALL Java_com_genyleap_genycaster_GenyPush_nativeActivationAllowed(
    JNIEnv* env, jclass, jstring id, jstring event, jstring binding)
{
    try { return activationAllowed(fromJava(env, id, 36), fromJava(env, event, 192), fromJava(env, binding, 36)); }
    catch (...) { return JNI_FALSE; }
}
} // extern "C"
