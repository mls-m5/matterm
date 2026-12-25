#include "android.h"

#include <cstdio>

#ifdef __ANDROID__
#include "scrollrecord.h"

#include <SDL.h>
#include <jni.h>
#endif

namespace android {

#ifdef __ANDROID__
namespace {
// Calls the activity's method `name` (JNI `signature`, returning void) with `args`, made by
// `make` from the environment; whatever goes wrong is dropped (the app goes on without it).
template <class Make>
void callActivity(const char *name, const char *signature, Make make) {
    auto *env = static_cast<JNIEnv *>(SDL_AndroidGetJNIEnv());
    auto activity = static_cast<jobject>(SDL_AndroidGetActivity());
    if (!env || !activity) {
        return;
    }
    jclass type = env->GetObjectClass(activity);
    if (jmethodID method = env->GetMethodID(type, name, signature)) {
        make(env, [&](auto... args) { env->CallVoidMethod(activity, method, args...); });
    }
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
    }
    env->DeleteLocalRef(type);
    env->DeleteLocalRef(activity);
}

// A Java string for the time of one call.
class JavaString {
public:
    JavaString(JNIEnv *env, const std::string &text, bool nullWhenEmpty = false)
        : env_(env), value_(nullWhenEmpty && text.empty() ? nullptr : env->NewStringUTF(text.c_str())) {}
    ~JavaString() {
        if (value_) {
            env_->DeleteLocalRef(value_);
        }
    }
    JavaString(const JavaString &) = delete;
    JavaString &operator=(const JavaString &) = delete;
    jstring get() const {
        return value_;
    }

private:
    JNIEnv *env_;
    jstring value_;
};
} // namespace

void pickDocument(int purpose, const std::string &name) {
    callActivity("pickDocument", "(ILjava/lang/String;)V", [&](JNIEnv *env, auto call) {
        const JavaString text(env, name);
        call(jint(purpose), text.get());
    });
}

void connection(const std::string &title, const std::string &text) {
    callActivity("connection", "(Ljava/lang/String;Ljava/lang/String;)V", [&](JNIEnv *env, auto call) {
        const JavaString t(env, title, true), x(env, text);
        call(t.get(), x.get());
    });
}
void recordTouches(bool on) {
    auto *env = static_cast<JNIEnv *>(SDL_AndroidGetJNIEnv());
    auto activity = static_cast<jobject>(SDL_AndroidGetActivity());
    if (!env || !activity) {
        return;
    }
    jclass type = env->GetObjectClass(activity);
    if (jmethodID method = env->GetStaticMethodID(type, "recordTouches", "(Z)V")) {
        env->CallStaticVoidMethod(type, method, jboolean(on));
    }
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
    }
    env->DeleteLocalRef(type);
    env->DeleteLocalRef(activity);
}
#else
void recordTouches(bool) {}
void pickDocument(int, const std::string &) {}
void connection(const std::string &, const std::string &) {}
#endif

} // namespace android

#ifdef __ANDROID__
// MattermSurface.nativeTouchSample (android/java/.../MattermSurface.java), on Android's UI thread.
extern "C" JNIEXPORT void JNICALL Java_se_laserskold_matterm_MattermSurface_nativeTouchSample(
    JNIEnv *, jclass, jint action, jint pointers, jint id, jfloat y, jfloat rawY, jint viewHeight, jint viewTop,
    jint history, jint tool, jint source) {
    char row[256];
    std::snprintf(row, sizeof row, "[\"A\",%.3f,%d,%d,%d,%.3f,%.3f,%d,%d,%d,%d,%d]", double(SDL_GetTicks64()) / 1000,
                  int(action), int(pointers), int(id), double(y), double(rawY), int(viewHeight), int(viewTop),
                  int(history), int(tool), int(source));
    frontend::ScrollRecord::fromElsewhere(row);
}

// MattermSurface.nativeTouchPassed: what was handed to SDL for a finger (the scroll record's P rows).
extern "C" JNIEXPORT void JNICALL Java_se_laserskold_matterm_MattermSurface_nativeTouchPassed(
    JNIEnv *, jclass, jint action, jint id, jfloat y, jfloat height) {
    char row[160];
    std::snprintf(row, sizeof row, "[\"P\",%.3f,%d,%d,%.6f,%.1f]", double(SDL_GetTicks64()) / 1000, int(action),
                  int(id), double(y), double(height));
    frontend::ScrollRecord::fromElsewhere(row);
}
#endif
