#pragma once

#include "library/Models.hpp"
#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct DetectedBrowserProfile {
    std::string displayName; // e.g. "Zen Browser (Default (release))"
    std::string ytDlpSpec;   // e.g. "firefox:C:/Users/.../zen/Profiles/xxx"
};

struct RemotePlaylist {
    std::string id;
    std::string title;
    std::string privacyStatus; // "private", "unlisted", "public", "likes"
    int itemCount = 0;
    Platform platform = Platform::YouTube;
};

class AccountManager {
public:
    AccountManager() = default;
    ~AccountManager();

    // --- YouTube OAuth 2.0 (Loopback, NO WebView) ---
    bool isYouTubeConnected(const std::string& refreshToken) const {
        return !refreshToken.empty() || !m_ytAccessToken.empty();
    }
    bool isBusy() const { return m_busy.load(); }
    std::string statusMessage() const;

    // Launches browser OAuth 2.0 flow on 127.0.0.1:48921; callback receives (ok, refreshToken, error)
    void startYouTubeOAuthAsync(
        const std::string& clientId,
        const std::string& clientSecret,
        std::function<void(bool ok, const std::string& refreshToken, const std::string& error)> cb);

    // Lists user's YouTube playlists (including Private) + Liked Videos ("LL")
    void fetchYouTubePlaylistsAsync(
        const std::string& clientId,
        const std::string& clientSecret,
        const std::string& refreshToken,
        std::function<void(bool ok, const std::vector<RemotePlaylist>& playlists, const std::string& error)> cb);

    // Fetches tracks from a specific YouTube playlistId (e.g. "LL" or private playlist ID) for manual selection
    void fetchYouTubePlaylistTracksAsync(
        const std::string& clientId,
        const std::string& clientSecret,
        const std::string& refreshToken,
        const std::string& playlistId,
        std::function<void(bool ok, const std::vector<Track>& tracks, const std::string& error)> cb);

    // Auto-detects all installed browsers & profiles (Zen, Firefox, LibreWolf, Floorp, Waterfox, Chrome, Brave, Edge, Vivaldi, Opera)
    static std::vector<DetectedBrowserProfile> detectInstalledBrowserProfiles();

    // Gently lists user's YouTube playlists (Likes + Private/Public) via browser session with anti-flag rate limiting
    void fetchYouTubeCookiePlaylistsAsync(
        const std::string& cookiesBrowserSpec,
        const std::string& cookiesFile,
        std::function<void(bool ok, const std::vector<RemotePlaylist>& playlists, const std::string& error)> cb);

    // --- YouTube Simple (Browser cookies / cookies.txt via yt-dlp, NO Client ID, NO WebView) ---
    void fetchYouTubeCookieTracksAsync(
        const std::string& playlistUrlOrLL,
        const std::string& cookiesBrowser,
        const std::string& cookiesFile,
        int maxItems,
        std::function<void(bool ok, const std::vector<Track>& tracks, const std::string& error)> cb);

    // --- TikTok (Browser cookies / cookies.txt via yt-dlp, NO WebView) ---
    // Fetches tracks from a TikTok profile, likes, favorites or collection URL for manual selection
    void fetchTikTokTracksAsync(
        const std::string& urlOrUsername,
        const std::string& cookiesBrowser,
        const std::string& cookiesFile,
        int maxItems,
        std::function<void(bool ok, const std::vector<Track>& tracks, const std::string& error)> cb);

    void disconnectYouTube();

private:
    void setStatus(const std::string& msg);
    bool ensureYouTubeAccessToken(const std::string& clientId, const std::string& clientSecret,
                                  const std::string& refreshToken, std::string& outErr);
    bool httpPostForm(const std::string& url, const std::string& body, std::string& outResponse, std::string& outErr);
    bool httpGetBearer(const std::string& url, const std::string& bearerToken, std::string& outResponse, std::string& outErr);
    static void openSystemBrowser(const std::string& url);
    static std::string urlEncode(const std::string& s);

    std::atomic<bool> m_busy{false};
    mutable std::mutex m_statusMtx;
    std::string m_status = "Non connecté";

    std::mutex m_tokenMtx;
    std::string m_ytAccessToken;
    long long m_ytTokenExpiresAt = 0;

    std::mutex m_workerMtx;
    std::vector<std::thread> m_workers;
};
