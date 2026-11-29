#include "library/LibraryManager.hpp"
#include "media/MediaPlayer.hpp"
#include "ui/AppLog.hpp"
#include "ui/AppUI.hpp"
#include "ui/IconStore.hpp"
#include "ui/Templates.hpp"

#include <android/configuration.h>
#include <android/log.h>
#include <android_native_app_glue.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <imgui.h>
#include <imgui_impl_android.h>
#include <imgui_impl_opengl3.h>
#include <jni.h>

#include <chrono>
#include <memory>
#include <string>

namespace {

struct EngineState {
    struct android_app* app = nullptr;
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLSurface surface = EGL_NO_SURFACE;
    EGLContext context = EGL_NO_CONTEXT;
    bool initialized = false;
    bool animating = true;
    float dpiScale = 2.0f;

    LibraryManager library;
    MediaPlayer player;
    IconStore icons;
    std::unique_ptr<AppUI> ui;
};

EngineState* g_state = nullptr;

void callVoidActivityMethod(struct android_app* app, const char* methodName) {
    if (!app || !app->activity || !app->activity->vm) return;
    JNIEnv* env = nullptr;
    bool attached = false;
    if (app->activity->vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) {
        if (app->activity->vm->AttachCurrentThread(&env, nullptr) != JNI_OK) return;
        attached = true;
    }
    jclass cls = env->GetObjectClass(app->activity->clazz);
    jmethodID mid = env->GetMethodID(cls, methodName, "()V");
    if (mid) env->CallVoidMethod(app->activity->clazz, mid);
    env->DeleteLocalRef(cls);
    if (attached) app->activity->vm->DetachCurrentThread();
}

void callBoolActivityMethod(struct android_app* app, const char* methodName, bool arg) {
    if (!app || !app->activity || !app->activity->vm) return;
    JNIEnv* env = nullptr;
    bool attached = false;
    if (app->activity->vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) {
        if (app->activity->vm->AttachCurrentThread(&env, nullptr) != JNI_OK) return;
        attached = true;
    }
    jclass cls = env->GetObjectClass(app->activity->clazz);
    jmethodID mid = env->GetMethodID(cls, methodName, "(Z)V");
    if (mid) env->CallVoidMethod(app->activity->clazz, mid, static_cast<jboolean>(arg));
    env->DeleteLocalRef(cls);
    if (attached) app->activity->vm->DetachCurrentThread();
}

bool initDisplay(EngineState* st) {
    if (!st->app->window) return false;

    const EGLint attribs[] = {
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_BLUE_SIZE, 8,
        EGL_GREEN_SIZE, 8,
        EGL_RED_SIZE, 8,
        EGL_ALPHA_SIZE, 8,
        EGL_NONE
    };

    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    eglInitialize(display, nullptr, nullptr);

    EGLConfig config;
    EGLint numConfigs = 0;
    eglChooseConfig(display, attribs, &config, 1, &numConfigs);

    EGLint format = 0;
    eglGetConfigAttrib(display, config, EGL_NATIVE_VISUAL_ID, &format);
    ANativeWindow_setBuffersGeometry(st->app->window, 0, 0, format);

    EGLSurface surface = eglCreateWindowSurface(display, config, st->app->window, nullptr);
    const EGLint ctxAttribs[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
    EGLContext context = eglCreateContext(display, config, EGL_NO_CONTEXT, ctxAttribs);

    if (eglMakeCurrent(display, surface, surface, context) == EGL_FALSE) {
        AppLog::instance().add("[EGL] eglMakeCurrent failed");
        return false;
    }

    st->display = display;
    st->surface = surface;
    st->context = context;

    int32_t density = AConfiguration_getDensity(st->app->config);
    st->dpiScale = (density > 0) ? (static_cast<float>(density) / 160.0f) : 2.5f;
    if (st->dpiScale < 1.5f) st->dpiScale = 1.5f;
    if (st->dpiScale > 4.0f) st->dpiScale = 4.0f;

    if (!st->initialized) {
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.FontGlobalScale = st->dpiScale;

        ImGui_ImplAndroid_Init(st->app->window);
        ImGui_ImplOpenGL3_Init("#version 300 es");

        std::string dataPath = std::string(st->app->activity->internalDataPath ? st->app->activity->internalDataPath : "/data/local/tmp") + "/library.json";
        st->library.load(dataPath);
        st->player.init();
        st->icons.loadAll(64);

        PlatformBridge bridge;
        bridge.requestPickAudioFile = [app = st->app]() {
            callVoidActivityMethod(app, "pickAudioFile");
        };
        bridge.setSoftKeyboardVisible = [app = st->app](bool vis) {
            callBoolActivityMethod(app, "setSoftKeyboardVisible", vis);
        };

        st->ui = std::make_unique<AppUI>(st->icons, st->library, st->player, std::move(bridge));
        st->ui->init();
        ImGui::GetStyle().ScaleAllSizes(st->dpiScale * 0.65f);
        st->initialized = true;
    } else {
        ImGui_ImplAndroid_Init(st->app->window);
        ImGui_ImplOpenGL3_Init("#version 300 es");
    }

    return true;
}

void termDisplay(EngineState* st) {
    if (st->display != EGL_NO_DISPLAY) {
        eglMakeCurrent(st->display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (st->context != EGL_NO_CONTEXT) eglDestroyContext(st->display, st->context);
        if (st->surface != EGL_NO_SURFACE) eglDestroySurface(st->display, st->surface);
        eglTerminate(st->display);
    }
    st->display = EGL_NO_DISPLAY;
    st->surface = EGL_NO_SURFACE;
    st->context = EGL_NO_CONTEXT;
}

int32_t handleInput(struct android_app* /*app*/, AInputEvent* event) {
    return ImGui_ImplAndroid_HandleInputEvent(event);
}

void handleCmd(struct android_app* app, int32_t cmd) {
    auto* st = static_cast<EngineState*>(app->userData);
    switch (cmd) {
        case APP_CMD_INIT_WINDOW:
            if (app->window) {
                initDisplay(st);
                st->animating = true;
            }
            break;
        case APP_CMD_TERM_WINDOW:
            if (st->initialized) {
                ImGui_ImplOpenGL3_Shutdown();
                ImGui_ImplAndroid_Shutdown();
            }
            termDisplay(st);
            st->animating = false;
            break;
        case APP_CMD_GAINED_FOCUS:
            st->animating = true;
            break;
        case APP_CMD_LOST_FOCUS:
            if (st->initialized) st->library.save();
            break;
        case APP_CMD_SAVE_STATE:
            if (st->initialized) st->library.save();
            break;
        default:
            break;
    }
}

} // namespace

extern "C" JNIEXPORT void JNICALL
Java_com_streampulse_app_MainActivity_nativeOnFilePicked(JNIEnv* env, jobject /*thiz*/, jstring jPath, jstring jName) {
    if (!g_state || !g_state->ui) return;
    const char* cPath = env->GetStringUTFChars(jPath, nullptr);
    const char* cName = env->GetStringUTFChars(jName, nullptr);
    std::string path = cPath ? cPath : "";
    std::string name = cName ? cName : "";
    if (cPath) env->ReleaseStringUTFChars(jPath, cPath);
    if (cName) env->ReleaseStringUTFChars(jName, cName);
    g_state->ui->onLocalFilePicked(path, name);
}

void android_main(struct android_app* app) {
    EngineState state;
    state.app = app;
    g_state = &state;

    app->userData = &state;
    app->onAppCmd = handleCmd;
    app->onInputEvent = handleInput;

    auto lastTime = std::chrono::steady_clock::now();
    bool prevWantText = false;

    while (true) {
        int events = 0;
        struct android_poll_source* source = nullptr;
        int timeoutMs = state.animating ? 0 : 100;

        while (ALooper_pollOnce(timeoutMs, nullptr, &events, reinterpret_cast<void**>(&source)) >= 0) {
            if (source) source->process(app, source);
            if (app->destroyRequested) {
                if (state.ui) state.ui->shutdown();
                state.player.shutdown();
                state.icons.destroyAll();
                if (state.initialized) {
                    ImGui_ImplOpenGL3_Shutdown();
                    ImGui_ImplAndroid_Shutdown();
                    ImGui::DestroyContext();
                }
                termDisplay(&state);
                g_state = nullptr;
                return;
            }
            timeoutMs = 0;
        }

        auto now = std::chrono::steady_clock::now();
        double dt = std::chrono::duration<double>(now - lastTime).count();
        lastTime = now;
        if (dt > 0.1) dt = 0.1;

        if (state.initialized && state.ui) {
            state.ui->update(dt);
        }

        if (state.animating && state.display != EGL_NO_DISPLAY && state.initialized && state.ui) {
            ImGui_ImplOpenGL3_NewFrame();
            ImGui_ImplAndroid_NewFrame();
            ImGui::NewFrame();

            ImGuiIO& io = ImGui::GetIO();
            if (io.WantTextInput != prevWantText) {
                prevWantText = io.WantTextInput;
                callBoolActivityMethod(app, "setSoftKeyboardVisible", prevWantText);
            }

            state.ui->render(24.0f * state.dpiScale * 0.5f, 16.0f * state.dpiScale * 0.5f);

            ImGui::Render();
            TemplatePalette pal = state.ui->activePalette();
            glViewport(0, 0, static_cast<GLsizei>(io.DisplaySize.x), static_cast<GLsizei>(io.DisplaySize.y));
            glClearColor(pal.bgMain.x, pal.bgMain.y, pal.bgMain.z, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
            ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
            eglSwapBuffers(state.display, state.surface);
        }
    }
}
