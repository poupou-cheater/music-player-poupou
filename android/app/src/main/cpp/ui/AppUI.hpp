#pragma once

#include "library/LibraryManager.hpp"
#include "library/LyricsManager.hpp"
#include "library/PlatformSync.hpp"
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
    AppUI(IconStore& icons, LibraryManager& library, PlatformSync& sync, LyricsManager& lyrics,
          MediaPlayer& player, PlatformBridge bridge);
    ~AppUI();

    void init(float dp = 2.5f);
    void shutdown();
    void update(double dtSeconds);
    void render(float dp, float safeTopPx, float safeBottomPx);

    void onLocalFilePicked(const std::string& filePath, const std::string& displayName);

    TemplatePalette activePalette() const;

private:
    float dp(float logicalPx) const { return logicalPx * m_dp; }
    void handleTouchScroll(bool horizontal = false);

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
    void renderTrackMenuModal();
    void renderPlaylistMenuModal();
    void renderRenamePlaylistModal();

    void playTrack(const std::string& playlistId, const Track& track);
    void enqueueTrack(const std::string& playlistId, const Track& track);
    void playNext();
    void playPrev();
    void applyAudioForTrack(const std::string& playlistId, const Track& track);
    void loadCoverImage(const std::string& path);
    void createDefaultCover();
    ImTextureID getTrackThumb(const Track& t);
    void updateSleepTimer(double dtSeconds);
    std::string sleepTimerStatusText() const;

    IconStore& m_icons;
    LibraryManager& m_library;
    PlatformSync& m_sync;
    LyricsManager& m_lyrics;
    MediaPlayer& m_player;
    PlatformBridge m_bridge;

    float m_dp = 2.5f;
    float m_appliedStyleDp = 0.0f;

    MainTab m_activeTab = MainTab::Playlists;
    std::string m_selectedPlaylistId;
    bool m_showLikedOnlyView = false;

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

    // Touch gesture helpers (long-press hold & drag-to-scroll guard)
    bool m_wasDragging = false;
    std::string m_holdTargetId;
    double m_holdAccumSec = 0.0;

    // Sleep Timer runtime state
    double m_sleepRemainingSec = 0.0;
    bool m_sleepWasEnabled = false;
    bool m_sleepPrevDurEnabled = false;
    int m_sleepPrevDurMin = 30;
    int m_lastClockTriggerKey = -1;

    // Textures
    GLTexture m_coverTexture;
    GLTexture m_defaultCoverTexture;
    std::string m_loadedCoverPath;
    std::unordered_map<std::string, GLTexture> m_thumbCache;

    // Pending async stream open
    std::mutex m_pendingMutex;
    bool m_hasPendingOpen = false;
    std::string m_pendingOpenUri;
    Track m_pendingTrack;
    std::string m_pendingPlaylistId;

    // Modals (Mobile-friendly popups instead of right-click)
    bool m_openCreatePlModal = false;
    char m_newPlNameBuf[128]{};

    bool m_openTrackMenu = false;
    std::string m_menuTrackPlId;
    Track m_menuTrack;

    bool m_openPlaylistMenu = false;
    std::string m_menuPlId;

    bool m_openRenamePlModal = false;
    char m_renamePlBuf[128]{};

    // Inputs
    char m_manualPathBuf[512]{};
    char m_manualTitleBuf[128]{};
    char m_manualArtistBuf[128]{};
    char m_searchFilterBuf[128]{};

    // Playlist Import & Direct Search
    char m_importPlUrlBuf[512]{};
    char m_importPlNameBuf[128]{};
    bool m_importAutoSync = true;
    bool m_importAutoDownload = false;

    int m_searchPlatformIdx = 0; // 0=YTMusic, 1=YouTube, 2=TikTok
    char m_directSearchBuf[256]{};
    std::mutex m_searchMutex;
    bool m_searching = false;
    std::string m_searchError;
    std::vector<Track> m_searchResults;

    // Incoming picked files from JNI thread
    std::mutex m_pickMutex;
    std::vector<std::pair<std::string, std::string>> m_pendingPickedFiles;
};
