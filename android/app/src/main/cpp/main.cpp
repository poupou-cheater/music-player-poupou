#include "library/LibraryManager.hpp"
#include "library/LyricsManager.hpp"
#include "library/PlatformSync.hpp"
#include "media/MediaPlayer.hpp"
#include "platform/AndroidBridge.hpp"
#include "ui/AppLog.hpp"
#include "ui/AppUI.hpp"
#include "ui/IconStore.hpp"
#include "ui/Templates.hpp"

#include <android/configuration.h>
#include <android/log.h>
#include <android/native_window.h>
#include <android_native_app_glue.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <imgui.h>
#include <imgui_impl_android.h>
#include <imgui_impl_opengl3.h>
#include <jni.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace {

struct EngineState {
    struct android_app* app = nullptr;
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLSurface surface = EGL_NO_SURFACE;
    EGLContext context = EGL_NO_CONTEXT;
    bool initialized = false;
    bool animating = true;
    float dp = 2.5f;
    float fontBuiltForDp = 0.0f;

    std::atomic<int> insetTopPx{-1};
    std::atomic<int> insetBottomPx{-1};

    std::mutex imeMutex;
    std::vector<std::string> imePendingText;
    std::vector<int> imePendingKeys;

    LibraryManager library;
    std::unique_ptr<PlatformSync> sync;
    LyricsManager lyrics;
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

void rebuildFontForDp(EngineState* st, float dp) {
    if (std::abs(st->fontBuiltForDp - dp) < 0.08f) return;
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();
    ImFontConfig cfg;
    cfg.SizePixels = std::round(15.0f * dp);
    cfg.OversampleH = 2;
    cfg.OversampleV = 2;
    io.Fonts->AddFontDefault(&cfg);
    io.Fonts->Build();
    io.FontGlobalScale = 1.0f;
    ImGui_ImplOpenGL3_DestroyFontsTexture();
    ImGui_ImplOpenGL3_CreateFontsTexture();
    st->fontBuiltForDp = dp;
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

    int32_t winW = ANativeWindow_getWidth(st->app->window);
    if (winW > 0) {
        st->dp = std::clamp(static_cast<float>(winW) / 390.0f, 1.5f, 4.5f);
    } else {
        int32_t density = AConfiguration_getDensity(st->app->config);
        st->dp = std::clamp((density > 0) ? (static_cast<float>(density) / 160.0f) : 2.5f, 1.5f, 4.5f);
    }

    if (!st->initialized) {
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_IsTouchScreen;

        ImGui_ImplAndroid_Init(st->app->window);
        ImGui_ImplOpenGL3_Init("#version 300 es");

        std::string filesDir = st->app->activity->internalDataPath ? st->app->activity->internalDataPath : "/data/local/tmp";
        std::string cacheDir = filesDir + "/cache";
        AndroidBridge::init(st->app->activity->vm, st->app->activity->clazz, filesDir, cacheDir);

        std::string dataPath = filesDir + "/library.json";
        st->library.load(dataPath);
        st->sync = std::make_unique<PlatformSync>(st->library);
        st->sync->start();
        st->sync->refreshNetworkStatusAsync();
        st->sync->syncAllAutoPlaylistsAsync();
        st->sync->hydrateMissingThumbnailsAsync();
        st->player.init();
        st->icons.loadAll(128);

        PlatformBridge bridge;
        bridge.requestPickAudioFile = []() {
            AndroidBridge::pickAudioFile();
        };
        bridge.setSoftKeyboardVisible = [](bool vis) {
            AndroidBridge::setSoftKeyboardVisible(vis);
        };

        st->ui = std::make_unique<AppUI>(st->icons, st->library, *st->sync, st->lyrics, st->player, std::move(bridge));
        st->ui->init(st->dp);
        rebuildFontForDp(st, st->dp);
        st->initialized = true;
    } else {
        ImGui_ImplAndroid_Init(st->app->window);
        ImGui_ImplOpenGL3_Init("#version 300 es");
        st->fontBuiltForDp = 0.0f;
        rebuildFontForDp(st, st->dp);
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

extern "C" JNIEXPORT void JNICALL
Java_com_streampulse_app_MainActivity_nativeOnInsetsChanged(JNIEnv* /*env*/, jobject /*thiz*/, jint topPx, jint bottomPx) {
    if (!g_state) return;
    g_state->insetTopPx.store(static_cast<int>(topPx));
    g_state->insetBottomPx.store(static_cast<int>(bottomPx));
}

extern "C" JNIEXPORT void JNICALL
Java_com_streampulse_app_MainActivity_nativeOnTextInput(JNIEnv* env, jobject /*thiz*/, jstring jText) {
    if (!g_state || !jText) return;
    const char* cText = env->GetStringUTFChars(jText, nullptr);
    if (cText) {
        std::lock_guard<std::mutex> lock(g_state->imeMutex);
        g_state->imePendingText.emplace_back(cText);
        env->ReleaseStringUTFChars(jText, cText);
    }
}

extern "C" JNIEXPORT void JNICALL
Java_com_streampulse_app_MainActivity_nativeOnSpecialKey(JNIEnv* /*env*/, jobject /*thiz*/, jint keyCode) {
    if (!g_state) return;
    std::lock_guard<std::mutex> lock(g_state->imeMutex);
    g_state->imePendingKeys.push_back(static_cast<int>(keyCode));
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
                if (state.sync) state.sync->stop();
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

            ImGuiIO& io = ImGui::GetIO();
            if (io.DisplaySize.x > 0.0f) {
                float newDp = std::clamp(io.DisplaySize.x / 390.0f, 1.5f, 4.5f);
                if (std::abs(newDp - state.dp) > 0.1f) {
                    state.dp = newDp;
                    rebuildFontForDp(&state, state.dp);
                }
            }

            {
                std::lock_guard<std::mutex> lock(state.imeMutex);
                for (const auto& txt : state.imePendingText) {
                    io.AddInputCharactersUTF8(txt.c_str());
                }
                state.imePendingText.clear();
                for (int kc : state.imePendingKeys) {
                    if (kc == 67) { // KEYCODE_DEL
                        io.AddKeyEvent(ImGuiKey_Backspace, true);
                        io.AddKeyEvent(ImGuiKey_Backspace, false);
                    } else if (kc == 66) { // KEYCODE_ENTER
                        io.AddKeyEvent(ImGuiKey_Enter, true);
                        io.AddKeyEvent(ImGuiKey_Enter, false);
                    }
                }
                state.imePendingKeys.clear();
            }

            ImGui::NewFrame();

            if (io.WantTextInput != prevWantText) {
                prevWantText = io.WantTextInput;
                callBoolActivityMethod(app, "setSoftKeyboardVisible", prevWantText);
            }

            int rawTop = state.insetTopPx.load();
            int rawBot = state.insetBottomPx.load();
            float safeTop = (rawTop >= 0) ? static_cast<float>(rawTop) : (28.0f * state.dp);
            float safeBot = (rawBot >= 0) ? static_cast<float>(rawBot) : (24.0f * state.dp);

            state.ui->render(state.dp, safeTop, safeBot);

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
