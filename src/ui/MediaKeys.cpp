#include "ui/MediaKeys.hpp"

#include <atomic>
#include <chrono>
#include <cstring>

#ifdef _WIN32

#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>
#include <windows.h>
#include <roapi.h>
#include <winstring.h>
#include <windows.media.h>
#include <systemmediatransportcontrolsinterop.h>

#pragma comment(lib, "runtimeobject.lib")

namespace {

namespace WFM = ABI::Windows::Foundation;
namespace WMM = ABI::Windows::Media;

using ButtonHandlerIface = WFM::ITypedEventHandler<
    WMM::SystemMediaTransportControls*,
    WMM::SystemMediaTransportControlsButtonPressedEventArgs*>;

std::wstring utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w(len > 0 ? len - 1 : 0, L'\0');
    if (len > 0) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), len);
    return w;
}

class HStringRef {
public:
    explicit HStringRef(const wchar_t* str) {
        if (str) {
            WindowsCreateString(str, static_cast<UINT32>(wcslen(str)), &m_hstr);
        }
    }
    ~HStringRef() {
        if (m_hstr) WindowsDeleteString(m_hstr);
    }
    HSTRING get() const { return m_hstr; }
private:
    HSTRING m_hstr = nullptr;
};

class SmtcButtonHandler final : public ButtonHandlerIface {
public:
    explicit SmtcButtonHandler(std::atomic<int>* outAction) : m_outAction(outAction) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == __uuidof(IUnknown) || riid == __uuidof(ButtonHandlerIface)) {
            *ppv = static_cast<ButtonHandlerIface*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(++m_refCount);
    }

    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = static_cast<ULONG>(--m_refCount);
        if (r == 0) delete this;
        return r;
    }

    HRESULT STDMETHODCALLTYPE Invoke(
        WMM::ISystemMediaTransportControls* /*sender*/,
        WMM::ISystemMediaTransportControlsButtonPressedEventArgs* args) override {
        if (!args || !m_outAction) return S_OK;
        WMM::SystemMediaTransportControlsButton btn{};
        if (SUCCEEDED(args->get_Button(&btn))) {
            switch (btn) {
                case WMM::SystemMediaTransportControlsButton_Play:
                case WMM::SystemMediaTransportControlsButton_Pause:
                    m_outAction->store(static_cast<int>(MediaAction::PlayPause));
                    break;
                case WMM::SystemMediaTransportControlsButton_Next:
                    m_outAction->store(static_cast<int>(MediaAction::Next));
                    break;
                case WMM::SystemMediaTransportControlsButton_Previous:
                    m_outAction->store(static_cast<int>(MediaAction::Prev));
                    break;
                case WMM::SystemMediaTransportControlsButton_Stop:
                    m_outAction->store(static_cast<int>(MediaAction::Stop));
                    break;
                default:
                    break;
            }
        }
        return S_OK;
    }

private:
    std::atomic<long> m_refCount{1};
    std::atomic<int>* m_outAction = nullptr;
};

struct WinSmtcContext {
    WMM::ISystemMediaTransportControls* smtc = nullptr;
    WMM::ISystemMediaTransportControlsDisplayUpdater* updater = nullptr;
    SmtcButtonHandler* handler = nullptr;
    EventRegistrationToken token{};
    bool hasToken = false;
    bool roInit = false;
    std::atomic<int> pendingAction{0};
};

} // namespace

void MediaKeys::init(GLFWwindow* window) {
    m_hwnd = window ? glfwGetWin32Window(window) : nullptr;
    if (!m_hwnd) return;

    auto* ctx = new WinSmtcContext();
    HRESULT hrRo = RoInitialize(RO_INIT_MULTITHREADED);
    ctx->roInit = SUCCEEDED(hrRo);

    HStringRef className(RuntimeClass_Windows_Media_SystemMediaTransportControls);
    ISystemMediaTransportControlsInterop* interop = nullptr;
    HRESULT hr = RoGetActivationFactory(
        className.get(),
        __uuidof(ISystemMediaTransportControlsInterop),
        reinterpret_cast<void**>(&interop)
    );

    if (SUCCEEDED(hr) && interop) {
        hr = interop->GetForWindow(
            static_cast<HWND>(m_hwnd),
            __uuidof(WMM::ISystemMediaTransportControls),
            reinterpret_cast<void**>(&ctx->smtc)
        );
        interop->Release();
    }

    if (SUCCEEDED(hr) && ctx->smtc) {
        ctx->smtc->get_DisplayUpdater(&ctx->updater);
        ctx->handler = new SmtcButtonHandler(&ctx->pendingAction);
        if (SUCCEEDED(ctx->smtc->add_ButtonPressed(ctx->handler, &ctx->token))) {
            ctx->hasToken = true;
        }
        ctx->smtc->put_IsPlayEnabled(TRUE);
        ctx->smtc->put_IsPauseEnabled(TRUE);
        ctx->smtc->put_IsNextEnabled(TRUE);
        ctx->smtc->put_IsPreviousEnabled(TRUE);
        ctx->smtc->put_IsStopEnabled(TRUE);
        ctx->smtc->put_PlaybackStatus(WMM::MediaPlaybackStatus_Closed);
    }

    m_nativeCtx = ctx;
    updateSmtcEnabled();
}

void MediaKeys::shutdown() {
    auto* ctx = static_cast<WinSmtcContext*>(m_nativeCtx);
    m_nativeCtx = nullptr;
    if (!ctx) return;

    if (ctx->smtc) {
        ctx->smtc->put_IsEnabled(FALSE);
        if (ctx->hasToken) {
            ctx->smtc->remove_ButtonPressed(ctx->token);
            ctx->hasToken = false;
        }
    }
    if (ctx->updater) { ctx->updater->Release(); ctx->updater = nullptr; }
    if (ctx->smtc) { ctx->smtc->Release(); ctx->smtc = nullptr; }
    if (ctx->handler) { ctx->handler->Release(); ctx->handler = nullptr; }
    if (ctx->roInit) { RoUninitialize(); }
    delete ctx;
}

void MediaKeys::setConfig(bool enabled, bool exclusive, bool forceFocus) {
    m_enabled = enabled;
    m_exclusive = exclusive;
    m_forceFocus = forceFocus;
    updateSmtcEnabled();
}

void MediaKeys::updateSmtcEnabled() {
    auto* ctx = static_cast<WinSmtcContext*>(m_nativeCtx);
    if (!ctx || !ctx->smtc) return;
    ctx->smtc->put_IsEnabled(m_enabled ? TRUE : FALSE);
}

void MediaKeys::updateMetadata(const std::string& title, const std::string& artist, const std::string& album) {
    auto* ctx = static_cast<WinSmtcContext*>(m_nativeCtx);
    if (!ctx || !ctx->updater) return;

    ctx->updater->put_Type(WMM::MediaPlaybackType_Music);
    WMM::IMusicDisplayProperties* musicProps = nullptr;
    if (SUCCEEDED(ctx->updater->get_MusicProperties(&musicProps)) && musicProps) {
        HStringRef hTitle(utf8ToWide(title).c_str());
        HStringRef hArtist(utf8ToWide(artist).c_str());
        HStringRef hAlbum(utf8ToWide(album).c_str());
        musicProps->put_Title(hTitle.get());
        musicProps->put_Artist(hArtist.get());
        if (!album.empty()) {
            musicProps->put_AlbumArtist(hAlbum.get());
        }
        musicProps->Release();
    }
    ctx->updater->Update();
}

void MediaKeys::setPlaybackStatus(bool isPlaying, bool isOpen) {
    auto* ctx = static_cast<WinSmtcContext*>(m_nativeCtx);
    if (!ctx || !ctx->smtc) return;

    if (!isOpen) {
        ctx->smtc->put_PlaybackStatus(WMM::MediaPlaybackStatus_Stopped);
    } else if (isPlaying) {
        ctx->smtc->put_PlaybackStatus(WMM::MediaPlaybackStatus_Playing);
    } else {
        ctx->smtc->put_PlaybackStatus(WMM::MediaPlaybackStatus_Paused);
    }
}

void MediaKeys::focusAppWindow() {
    if (!m_hwnd) return;
    HWND hwnd = static_cast<HWND>(m_hwnd);
    if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
    SetForegroundWindow(hwnd);
}

MediaAction MediaKeys::pollGlobalMediaKey() {
    if (!m_enabled) return MediaAction::None;
    auto* ctx = static_cast<WinSmtcContext*>(m_nativeCtx);
    if (!ctx) return MediaAction::None;

    int act = ctx->pendingAction.exchange(0);
    if (act == 0) return MediaAction::None;

    static auto s_lastTrigger = std::chrono::steady_clock::now() - std::chrono::seconds(1);
    auto now = std::chrono::steady_clock::now();
    if (std::chrono::duration_cast<std::chrono::milliseconds>(now - s_lastTrigger).count() < 120) {
        return MediaAction::None;
    }
    s_lastTrigger = now;
    return static_cast<MediaAction>(act);
}

#else // Linux / Unix (MPRIS2 over D-Bus)

#ifdef STREAMPULSE_HAS_DBUS
#include <dbus/dbus.h>
#endif

namespace {
struct LinuxMprisContext {
    std::atomic<int> pendingAction{0};
    std::string title;
    std::string artist;
    std::string album;
    bool playing = false;
#ifdef STREAMPULSE_HAS_DBUS
    DBusConnection* conn = nullptr;
#endif
};
} // namespace

void MediaKeys::init(GLFWwindow* window) {
    m_hwnd = window;
    auto* ctx = new LinuxMprisContext();
#ifdef STREAMPULSE_HAS_DBUS
    DBusError err;
    dbus_error_init(&err);
    ctx->conn = dbus_bus_get(DBUS_BUS_SESSION, &err);
    if (dbus_error_is_set(&err)) {
        dbus_error_free(&err);
        ctx->conn = nullptr;
    }
    if (ctx->conn) {
        dbus_bus_request_name(ctx->conn, "org.mpris.MediaPlayer2.streampulse",
                              DBUS_NAME_FLAG_REPLACE_EXISTING, &err);
        if (dbus_error_is_set(&err)) dbus_error_free(&err);
    }
#endif
    m_nativeCtx = ctx;
}

void MediaKeys::shutdown() {
    auto* ctx = static_cast<LinuxMprisContext*>(m_nativeCtx);
    m_nativeCtx = nullptr;
    if (!ctx) return;
#ifdef STREAMPULSE_HAS_DBUS
    if (ctx->conn) {
        dbus_connection_unref(ctx->conn);
        ctx->conn = nullptr;
    }
#endif
    delete ctx;
}

void MediaKeys::setConfig(bool enabled, bool exclusive, bool forceFocus) {
    m_enabled = enabled;
    m_exclusive = exclusive;
    m_forceFocus = forceFocus;
}

void MediaKeys::updateSmtcEnabled() {}

void MediaKeys::updateMetadata(const std::string& title, const std::string& artist, const std::string& album) {
    auto* ctx = static_cast<LinuxMprisContext*>(m_nativeCtx);
    if (!ctx) return;
    ctx->title = title;
    ctx->artist = artist;
    ctx->album = album;
}

void MediaKeys::setPlaybackStatus(bool isPlaying, bool /*isOpen*/) {
    auto* ctx = static_cast<LinuxMprisContext*>(m_nativeCtx);
    if (!ctx) return;
    ctx->playing = isPlaying;
}

void MediaKeys::focusAppWindow() {
    if (m_hwnd) {
        glfwFocusWindow(static_cast<GLFWwindow*>(m_hwnd));
    }
}

MediaAction MediaKeys::pollGlobalMediaKey() {
    if (!m_enabled) return MediaAction::None;
    auto* ctx = static_cast<LinuxMprisContext*>(m_nativeCtx);
    if (!ctx) return MediaAction::None;
#ifdef STREAMPULSE_HAS_DBUS
    if (ctx->conn) {
        dbus_connection_read_write(ctx->conn, 0);
        while (DBusMessage* msg = dbus_connection_pop_message(ctx->conn)) {
            if (dbus_message_is_method_call(msg, "org.mpris.MediaPlayer2.Player", "PlayPause") ||
                dbus_message_is_method_call(msg, "org.mpris.MediaPlayer2.Player", "Play") ||
                dbus_message_is_method_call(msg, "org.mpris.MediaPlayer2.Player", "Pause")) {
                ctx->pendingAction.store(static_cast<int>(MediaAction::PlayPause));
                if (DBusMessage* reply = dbus_message_new_method_return(msg)) {
                    dbus_connection_send(ctx->conn, reply, nullptr);
                    dbus_message_unref(reply);
                }
            } else if (dbus_message_is_method_call(msg, "org.mpris.MediaPlayer2.Player", "Next")) {
                ctx->pendingAction.store(static_cast<int>(MediaAction::Next));
                if (DBusMessage* reply = dbus_message_new_method_return(msg)) {
                    dbus_connection_send(ctx->conn, reply, nullptr);
                    dbus_message_unref(reply);
                }
            } else if (dbus_message_is_method_call(msg, "org.mpris.MediaPlayer2.Player", "Previous")) {
                ctx->pendingAction.store(static_cast<int>(MediaAction::Prev));
                if (DBusMessage* reply = dbus_message_new_method_return(msg)) {
                    dbus_connection_send(ctx->conn, reply, nullptr);
                    dbus_message_unref(reply);
                }
            } else if (dbus_message_is_method_call(msg, "org.mpris.MediaPlayer2.Player", "Stop")) {
                ctx->pendingAction.store(static_cast<int>(MediaAction::Stop));
                if (DBusMessage* reply = dbus_message_new_method_return(msg)) {
                    dbus_connection_send(ctx->conn, reply, nullptr);
                    dbus_message_unref(reply);
                }
            }
            dbus_message_unref(msg);
        }
    }
#endif
    int act = ctx->pendingAction.exchange(0);
    return static_cast<MediaAction>(act);
}

#endif

std::string MediaKeys::keyName(int glfwKey) {
    if (glfwKey == GLFW_KEY_SPACE) return "Space";
    if (glfwKey == GLFW_KEY_LEFT) return "Left";
    if (glfwKey == GLFW_KEY_RIGHT) return "Right";
    if (glfwKey == GLFW_KEY_UP) return "Up";
    if (glfwKey == GLFW_KEY_DOWN) return "Down";
    if (glfwKey == GLFW_KEY_ESCAPE) return "Esc";
    if (glfwKey == GLFW_KEY_ENTER) return "Enter";
    const char* name = glfwGetKeyName(glfwKey, 0);
    if (name && name[0]) {
        std::string s(name);
        for (char& c : s) c = static_cast<char>(toupper(static_cast<unsigned char>(c)));
        return s;
    }
    return "Key " + std::to_string(glfwKey);
}
