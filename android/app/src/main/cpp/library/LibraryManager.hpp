#pragma once

#include "library/Models.hpp"
#include <mutex>
#include <optional>
#include <string>
#include <vector>

struct PlaylistSummary {
    std::string id;
    std::string name;
    Platform platform = Platform::Local;
    bool favorite = false;
    size_t trackCount = 0;
};

class LibraryManager {
public:
    void load(const std::string& jsonPath);
    void save() const;

    static Platform detectPlatform(const std::string& url);
    static std::string sanitizeId(const std::string& raw);

    std::vector<Playlist> playlistsCopy() const;
    std::vector<PlaylistSummary> playlistSummaries() const;
    std::optional<Playlist> getPlaylist(const std::string& playlistId) const;
    std::optional<Track> getTrack(const std::string& playlistId, const std::string& trackId) const;

    std::string createPlaylist(const std::string& name, Platform platform, const std::string& sourceUrl = "",
                               bool autoSync = false, bool autoDownload = false, bool preferVideo = false);
    void deletePlaylist(const std::string& playlistId);
    void renamePlaylist(const std::string& playlistId, const std::string& newName);
    void togglePlaylistFavorite(const std::string& playlistId);

    void addTrackToPlaylist(const std::string& playlistId, const Track& track);
    void removeTrackFromPlaylist(const std::string& playlistId, const std::string& trackId);
    void addLocalTrack(const std::string& playlistId, const std::string& mediaPath,
                       const std::string& coverImagePath, const std::string& title,
                       const std::string& artist, bool isVideo = false);
    void toggleTrackLike(const std::string& playlistId, const std::string& trackId);
    void setPlaylistAudioOverride(const std::string& playlistId, const AudioOverride& ov);
    void setTrackAudioOverride(const std::string& playlistId, const std::string& trackId, const AudioOverride& ov);

    AppSettings settings() const;
    void updateSettings(const AppSettings& s);

    bool offlineMode() const;
    void setOfflineMode(bool offline);

    GuiTemplate activeTemplate() const;
    void setActiveTemplate(GuiTemplate tpl);

    float volume() const;
    void setVolume(float vol);

private:
    void ensureDefaultPlaylists();

    mutable std::mutex m_mtx;
    std::string m_jsonPath;
    mutable std::string m_lastSavedDump;
    std::vector<Playlist> m_playlists;
    AppSettings m_settings;
};
