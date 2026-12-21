#pragma once

#include <GLFW/glfw3.h>
#include <string>

enum class MediaAction {
    None = 0,
    PlayPause,
    Next,
    Prev,
    Stop
};

class MediaKeys {
public:
    void init(GLFWwindow* window);
    void shutdown();
    void setConfig(bool enabled, bool exclusive, bool forceFocus);
    void focusAppWindow();

    // Native OS Media Transport Controls (Windows SMTC / Linux MPRIS2)
    void updateMetadata(const std::string& title, const std::string& artist, const std::string& album = "");
    void setPlaybackStatus(bool isPlaying, bool isOpen);

    MediaAction pollGlobalMediaKey();
    static std::string keyName(int glfwKey);

private:
    void updateSmtcEnabled();

    bool m_enabled = true;
    bool m_exclusive = false; // Kept for settings compatibility; native SMTC/MPRIS does not steal keys
    bool m_forceFocus = false;
    void* m_hwnd = nullptr;
    void* m_nativeCtx = nullptr; // Platform-specific SMTC (Win32) or MPRIS2 (Linux) context
};
