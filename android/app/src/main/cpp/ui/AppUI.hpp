#pragma once

#include "library/LibraryManager.hpp"
#include "media/MediaPlayer.hpp"
#include "render/GLTexture.hpp"
#include "ui/IconStore.hpp"
#include "ui/Templates.hpp"

#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

enum class MainTab {
    Playlists = 0,
    Import,
    Queue,
    SleepTimer,
    Settings
};

struct QueueEntry {
    std::string playlistId;
    Track track;
};

struct PlatformBridge {
    std::function<void()> requestPickAudioFile;
    std::function<void(bool)> setSoftKeyboardVisible;
};

class AppUI {
public:
    AppUI(IconStore& icons, LibraryManager& library, MediaPlayer& player, PlatformBridge bridge);
    ~AppUI();

    void init();
    void shutdown();
    void update(double dtSeconds);
    void render(float safeTopPx, float safeBottomPx);

    // Called from JNI when user picks a local audio file via Android SAF
    void onLocalFilePicked(const std::string& filePath, const std::string& displayName);

    TemplatePalette activePalette() const;

private:
    void renderTopBar();
    void renderPlaylistsTab();
    void renderImportTab();
    void renderQueueTab();
    void renderSleepTimerTab();
    void renderSettingsTab();
    void renderBottomNav();
    void renderMiniPlayerBar();
    void renderPhoneFocusPlayer();
    void renderCreatePlaylistModal();

    void playTrack(const std::string& playlistId, const Track& track);
    void enqueueTrack(const std::string& playlistId, const Track& track);
    void playNext();
    void playPrev();
    void applyAudioForTrack(const std::string& playlistId, const Track& track);
    void loadCoverImage(const std::string& path);
    void createDefaultCover();
    void updateSleepTimer(double dtSeconds);
    void resetSleepTimerCountdown();
    std::string sleepTimerStatusText() const;

    IconStore& m_icons;
    LibraryManager& m_library;
    MediaPlayer& m_player;
    PlatformBridge m_bridge;

    MainTab m_activeTab = MainTab::Playlists;
    std::string m_selectedPlaylistId;
    bool m_showLikedOnlyView = false;
    bool m_showOfflineOnlyView = false;

    // Playback & Queue
    std::string m_currentPlaylistId;
    Track m_currentTrack;
    bool m_hasCurrentTrack = false;
    bool m_shuffle = false;
    int m_repeatMode = 0; // 0 = None, 1 = Repeat One, 2 = Repeat All
    std::vector<QueueEntry> m_queue;
    int m_queueIndex = -1;
    bool m_playingFromQueue = false;
    std::string m_playbackNotice;

    // Phone Focus Player & Animations (cubic ease: 1 - (1 - t)^3)
    bool m_focusPlayerOpen = false;
    float m_focusAnim = 0.0f;
    bool m_mobileFocusQueue = false;
    float m_mobQueueAnim = 0.0f;

    // Sleep Timer runtime state
    double m_sleepRemainingSec = 0.0;
    bool m_sleepWasEnabled = false;
    bool m_sleepPrevDurEnabled = false;
    int m_sleepPrevDurMin = 30;
    int m_lastClockTriggerKey = -1; // YYYYMMDDHHMM guard so clock only triggers once per minute

    // Textures
    GLTexture m_coverTexture;
    GLTexture m_defaultCoverTexture;
    std::string m_loadedCoverPath;

    // Create Playlist modal
    bool m_openCreatePlModal = false;
    char m_newPlNameBuf[128]{};

    // Manual local path input
    char m_manualPathBuf[512]{};
    char m_manualTitleBuf[128]{};
    char m_manualArtistBuf[128]{};
    char m_searchFilterBuf[128]{};

    // Incoming picked files from JNI thread
    std::mutex m_pickMutex;
    std::vector<std::pair<std::string, std::string>> m_pendingPickedFiles;
};
