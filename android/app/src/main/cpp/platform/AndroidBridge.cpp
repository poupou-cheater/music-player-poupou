#include "platform/AndroidBridge.hpp"
#include "ui/AppLog.hpp"

#include <jni.h>
#include <mutex>

namespace AndroidBridge {

namespace {
JavaVM* g_vm = nullptr;
jobject g_activity = nullptr;
std::string g_filesDir;
std::string g_cacheDir;
std::mutex g_jniMtx;

struct JniEnvGuard {
    JNIEnv* env = nullptr;
    bool attached = false;
    JniEnvGuard() {
        if (!g_vm) return;
        if (g_vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) {
            if (g_vm->AttachCurrentThread(&env, nullptr) == JNI_OK) {
                attached = true;
            } else {
                env = nullptr;
            }
        }
    }
    ~JniEnvGuard() {
        if (attached && g_vm) g_vm->DetachCurrentThread();
    }
};

std::string jstringToStd(JNIEnv* env, jstring js) {
    if (!env || !js) return {};
    const char* chars = env->GetStringUTFChars(js, nullptr);
    std::string out = chars ? chars : "";
    if (chars) env->ReleaseStringUTFChars(js, chars);
    return out;
}

jobjectArray makeHeaderArray(JNIEnv* env, const std::vector<std::pair<std::string, std::string>>& headers) {
    jclass strCls = env->FindClass("java/lang/String");
    jobjectArray arr = env->NewObjectArray(static_cast<jsize>(headers.size() * 2), strCls, nullptr);
    for (size_t i = 0; i < headers.size(); ++i) {
        jstring k = env->NewStringUTF(headers[i].first.c_str());
        jstring v = env->NewStringUTF(headers[i].second.c_str());
        env->SetObjectArrayElement(arr, static_cast<jsize>(i * 2), k);
        env->SetObjectArrayElement(arr, static_cast<jsize>(i * 2 + 1), v);
        env->DeleteLocalRef(k);
        env->DeleteLocalRef(v);
    }
    env->DeleteLocalRef(strCls);
    return arr;
}
} // namespace

void init(void* javaVm, void* activityObj, const std::string& filesDirPath, const std::string& cacheDirPath) {
    std::lock_guard<std::mutex> lock(g_jniMtx);
    g_vm = static_cast<JavaVM*>(javaVm);
    g_filesDir = filesDirPath;
    g_cacheDir = cacheDirPath;
    if (g_vm && activityObj) {
        JniEnvGuard jni;
        if (jni.env) {
            if (g_activity) jni.env->DeleteGlobalRef(g_activity);
            g_activity = jni.env->NewGlobalRef(static_cast<jobject>(activityObj));
        }
    }
}

const std::string& filesDir() { return g_filesDir; }
const std::string& cacheDir() { return g_cacheDir; }

bool isNetworkAvailable() {
    JniEnvGuard jni;
    if (!jni.env || !g_activity) return true;
    jclass cls = jni.env->GetObjectClass(g_activity);
    jmethodID mid = jni.env->GetMethodID(cls, "isNetworkAvailable", "()Z");
    bool ok = mid ? static_cast<bool>(jni.env->CallBooleanMethod(g_activity, mid)) : true;
    jni.env->DeleteLocalRef(cls);
    return ok;
}

HttpResponse httpGet(const std::string& url, const std::vector<std::pair<std::string, std::string>>& headers) {
    HttpResponse resp;
    JniEnvGuard jni;
    if (!jni.env || !g_activity) { resp.error = "JNI not initialized"; return resp; }

    jclass cls = jni.env->GetObjectClass(g_activity);
    jmethodID mid = jni.env->GetMethodID(cls, "httpRequest",
        "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;[Ljava/lang/String;)Ljava/lang/String;");
    if (!mid) {
        jni.env->DeleteLocalRef(cls);
        resp.error = "httpRequest method missing";
        return resp;
    }

    jstring jMethod = jni.env->NewStringUTF("GET");
    jstring jUrl = jni.env->NewStringUTF(url.c_str());
    jobjectArray jHeaders = makeHeaderArray(jni.env, headers);

    jstring jRes = static_cast<jstring>(jni.env->CallObjectMethod(g_activity, mid, jMethod, jUrl, nullptr, jHeaders));
    std::string raw = jstringToStd(jni.env, jRes);

    if (jRes) jni.env->DeleteLocalRef(jRes);
    jni.env->DeleteLocalRef(jHeaders);
    jni.env->DeleteLocalRef(jUrl);
    jni.env->DeleteLocalRef(jMethod);
    jni.env->DeleteLocalRef(cls);

    auto sep = raw.find('\n');
    if (sep != std::string::npos) {
        try { resp.statusCode = std::stoi(raw.substr(0, sep)); } catch (...) { resp.statusCode = 0; }
        resp.body = raw.substr(sep + 1);
    } else {
        resp.error = raw;
    }
    return resp;
}

HttpResponse httpPost(const std::string& url, const std::string& body,
                      const std::vector<std::pair<std::string, std::string>>& headers) {
    HttpResponse resp;
    JniEnvGuard jni;
    if (!jni.env || !g_activity) { resp.error = "JNI not initialized"; return resp; }

    jclass cls = jni.env->GetObjectClass(g_activity);
    jmethodID mid = jni.env->GetMethodID(cls, "httpRequest",
        "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;[Ljava/lang/String;)Ljava/lang/String;");
    if (!mid) {
        jni.env->DeleteLocalRef(cls);
        resp.error = "httpRequest method missing";
        return resp;
    }

    jstring jMethod = jni.env->NewStringUTF("POST");
    jstring jUrl = jni.env->NewStringUTF(url.c_str());
    jstring jBody = jni.env->NewStringUTF(body.c_str());
    jobjectArray jHeaders = makeHeaderArray(jni.env, headers);

    jstring jRes = static_cast<jstring>(jni.env->CallObjectMethod(g_activity, mid, jMethod, jUrl, jBody, jHeaders));
    std::string raw = jstringToStd(jni.env, jRes);

    if (jRes) jni.env->DeleteLocalRef(jRes);
    jni.env->DeleteLocalRef(jHeaders);
    jni.env->DeleteLocalRef(jBody);
    jni.env->DeleteLocalRef(jUrl);
    jni.env->DeleteLocalRef(jMethod);
    jni.env->DeleteLocalRef(cls);

    auto sep = raw.find('\n');
    if (sep != std::string::npos) {
        try { resp.statusCode = std::stoi(raw.substr(0, sep)); } catch (...) { resp.statusCode = 0; }
        resp.body = raw.substr(sep + 1);
    } else {
        resp.error = raw;
    }
    return resp;
}

bool downloadFile(const std::string& url, const std::string& destPath,
                  const std::vector<std::pair<std::string, std::string>>& headers) {
    JniEnvGuard jni;
    if (!jni.env || !g_activity) return false;
    jclass cls = jni.env->GetObjectClass(g_activity);
    jmethodID mid = jni.env->GetMethodID(cls, "downloadFile",
        "(Ljava/lang/String;Ljava/lang/String;[Ljava/lang/String;)Z");
    if (!mid) { jni.env->DeleteLocalRef(cls); return false; }

    jstring jUrl = jni.env->NewStringUTF(url.c_str());
    jstring jDest = jni.env->NewStringUTF(destPath.c_str());
    jobjectArray jHeaders = makeHeaderArray(jni.env, headers);

    bool ok = static_cast<bool>(jni.env->CallBooleanMethod(g_activity, mid, jUrl, jDest, jHeaders));

    jni.env->DeleteLocalRef(jHeaders);
    jni.env->DeleteLocalRef(jDest);
    jni.env->DeleteLocalRef(jUrl);
    jni.env->DeleteLocalRef(cls);
    return ok;
}

void pickAudioFile() {
    JniEnvGuard jni;
    if (!jni.env || !g_activity) return;
    jclass cls = jni.env->GetObjectClass(g_activity);
    jmethodID mid = jni.env->GetMethodID(cls, "pickAudioFile", "()V");
    if (mid) jni.env->CallVoidMethod(g_activity, mid);
    jni.env->DeleteLocalRef(cls);
}

void setSoftKeyboardVisible(bool visible) {
    JniEnvGuard jni;
    if (!jni.env || !g_activity) return;
    jclass cls = jni.env->GetObjectClass(g_activity);
    jmethodID mid = jni.env->GetMethodID(cls, "setSoftKeyboardVisible", "(Z)V");
    if (mid) jni.env->CallVoidMethod(g_activity, mid, static_cast<jboolean>(visible));
    jni.env->DeleteLocalRef(cls);
}

bool androidMediaOpen(const std::string& uriOrPath) {
    JniEnvGuard jni;
    if (!jni.env || !g_activity) return false;
    jclass cls = jni.env->GetObjectClass(g_activity);
    jmethodID mid = jni.env->GetMethodID(cls, "androidMediaOpen", "(Ljava/lang/String;)Z");
    jstring jUri = jni.env->NewStringUTF(uriOrPath.c_str());
    bool ok = mid ? static_cast<bool>(jni.env->CallBooleanMethod(g_activity, mid, jUri)) : false;
    jni.env->DeleteLocalRef(jUri);
    jni.env->DeleteLocalRef(cls);
    return ok;
}

void androidMediaPlay() {
    JniEnvGuard jni;
    if (!jni.env || !g_activity) return;
    jclass cls = jni.env->GetObjectClass(g_activity);
    jmethodID mid = jni.env->GetMethodID(cls, "androidMediaPlay", "()V");
    if (mid) jni.env->CallVoidMethod(g_activity, mid);
    jni.env->DeleteLocalRef(cls);
}

void androidMediaPause() {
    JniEnvGuard jni;
    if (!jni.env || !g_activity) return;
    jclass cls = jni.env->GetObjectClass(g_activity);
    jmethodID mid = jni.env->GetMethodID(cls, "androidMediaPause", "()V");
    if (mid) jni.env->CallVoidMethod(g_activity, mid);
    jni.env->DeleteLocalRef(cls);
}

void androidMediaStop() {
    JniEnvGuard jni;
    if (!jni.env || !g_activity) return;
    jclass cls = jni.env->GetObjectClass(g_activity);
    jmethodID mid = jni.env->GetMethodID(cls, "androidMediaStop", "()V");
    if (mid) jni.env->CallVoidMethod(g_activity, mid);
    jni.env->DeleteLocalRef(cls);
}

void androidMediaSeek(double seconds) {
    JniEnvGuard jni;
    if (!jni.env || !g_activity) return;
    jclass cls = jni.env->GetObjectClass(g_activity);
    jmethodID mid = jni.env->GetMethodID(cls, "androidMediaSeek", "(D)V");
    if (mid) jni.env->CallVoidMethod(g_activity, mid, static_cast<jdouble>(seconds));
    jni.env->DeleteLocalRef(cls);
}

void androidMediaSetVolume(float volume) {
    JniEnvGuard jni;
    if (!jni.env || !g_activity) return;
    jclass cls = jni.env->GetObjectClass(g_activity);
    jmethodID mid = jni.env->GetMethodID(cls, "androidMediaSetVolume", "(F)V");
    if (mid) jni.env->CallVoidMethod(g_activity, mid, static_cast<jfloat>(volume));
    jni.env->DeleteLocalRef(cls);
}

bool androidMediaIsPlaying() {
    JniEnvGuard jni;
    if (!jni.env || !g_activity) return false;
    jclass cls = jni.env->GetObjectClass(g_activity);
    jmethodID mid = jni.env->GetMethodID(cls, "androidMediaIsPlaying", "()Z");
    bool ok = mid ? static_cast<bool>(jni.env->CallBooleanMethod(g_activity, mid)) : false;
    jni.env->DeleteLocalRef(cls);
    return ok;
}

bool androidMediaConsumeEnded() {
    JniEnvGuard jni;
    if (!jni.env || !g_activity) return false;
    jclass cls = jni.env->GetObjectClass(g_activity);
    jmethodID mid = jni.env->GetMethodID(cls, "androidMediaConsumeEnded", "()Z");
    bool ok = mid ? static_cast<bool>(jni.env->CallBooleanMethod(g_activity, mid)) : false;
    jni.env->DeleteLocalRef(cls);
    return ok;
}

double androidMediaPositionSeconds() {
    JniEnvGuard jni;
    if (!jni.env || !g_activity) return 0.0;
    jclass cls = jni.env->GetObjectClass(g_activity);
    jmethodID mid = jni.env->GetMethodID(cls, "androidMediaPositionSeconds", "()D");
    double val = mid ? static_cast<double>(jni.env->CallDoubleMethod(g_activity, mid)) : 0.0;
    jni.env->DeleteLocalRef(cls);
    return val;
}

double androidMediaDurationSeconds() {
    JniEnvGuard jni;
    if (!jni.env || !g_activity) return 0.0;
    jclass cls = jni.env->GetObjectClass(g_activity);
    jmethodID mid = jni.env->GetMethodID(cls, "androidMediaDurationSeconds", "()D");
    double val = mid ? static_cast<double>(jni.env->CallDoubleMethod(g_activity, mid)) : 0.0;
    jni.env->DeleteLocalRef(cls);
    return val;
}

} // namespace AndroidBridge
