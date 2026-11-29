#include "library/LibraryManager.hpp"
#include "ui/AppLog.hpp"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <random>
#include <unordered_map>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

std::string randomHexId(size_t len = 12) {
    static constexpr char hex[] = "0123456789abcdef";
    static thread_local std::mt19937 rng{std::random_device{}()};
    std::uniform_int_distribution<int> dist(0, 15);
    std::string out;
    out.reserve(len);
    for (size_t i = 0; i < len; ++i) out.push_back(hex[dist(rng)]);
    return out;
}

json audioOverrideToJson(const AudioOverride& ov) {
    return json{
        {"enabled", ov.enabled},
        {"gainDb", ov.gainDb},
        {"preset", static_cast<int>(ov.preset)},
        {"eqGainsDb", ov.eqGainsDb}
    };
}

AudioOverride audioOverrideFromJson(const json& j) {
    AudioOverride ov;
    if (!j.is_object()) return ov;
    ov.enabled = j.value("enabled", false);
    ov.gainDb = j.value("gainDb", 0.0f);
    ov.preset = static_cast<AudioPreset>(std::clamp(j.value("preset", 4), 0, 4));
    if (j.contains("eqGainsDb") && j["eqGainsDb"].is_array() && j["eqGainsDb"].size() == 5) {
        for (size_t i = 0; i < 5; ++i) ov.eqGainsDb[i] = j["eqGainsDb"][i].get<float>();
    }
    return ov;
}

json trackToJson(const Track& t) {
    return json{
        {"id", t.id},
        {"title", t.title},
        {"artist", t.artist},
        {"platform", static_cast<int>(t.platform)},
        {"sourceUrl", t.sourceUrl},
        {"durationSec", t.durationSec},
        {"isVideo", t.isVideo},
        {"thumbnailUrl", t.thumbnailUrl},
        {"localThumbnailPath", t.localThumbnailPath},
        {"localMediaPath", t.localMediaPath},
        {"downloadState", static_cast<int>(t.downloadState)},
        {"liked", t.liked},
        {"tags", t.tags},
        {"audioOverride", audioOverrideToJson(t.audioOverride)}
    };
}

Track trackFromJson(const json& j) {
    Track t;
    t.id = j.value("id", randomHexId());
    t.title = j.value("title", "Unknown");
    t.artist = j.value("artist", "");
    t.platform = static_cast<Platform>(std::clamp(j.value("platform", 3), 0, 3));
    t.sourceUrl = j.value("sourceUrl", "");
    t.durationSec = j.value("durationSec", 0.0);
    t.isVideo = j.value("isVideo", false);
    t.thumbnailUrl = j.value("thumbnailUrl", "");
    t.localThumbnailPath = j.value("localThumbnailPath", "");
    t.localMediaPath = j.value("localMediaPath", "");
    t.downloadState = static_cast<DownloadState>(std::clamp(j.value("downloadState", 0), 0, 4));
    t.liked = j.value("liked", false);
    if (j.contains("tags") && j["tags"].is_array()) {
        for (const auto& tg : j["tags"]) {
            if (tg.is_string()) t.tags.push_back(tg.get<std::string>());
        }
    }
    if (j.contains("audioOverride")) t.audioOverride = audioOverrideFromJson(j["audioOverride"]);
    return t;
}

json settingsToJson(const AppSettings& s) {
    json customThemesJson = json::array();
    for (const auto& ct : s.customThemes) {
        customThemesJson.push_back(json{
            {"name", ct.name},
            {"bgMain", ct.bgMain},
            {"bgSidebar", ct.bgSidebar},
            {"bgCard", ct.bgCard},
            {"accent", ct.accent},
            {"accentSecondary", ct.accentSecondary},
            {"textPrimary", ct.textPrimary},
            {"rounding", ct.rounding}
        });
    }
    json customAudioJson = json::array();
    for (const auto& ca : s.customAudioProfiles) {
        customAudioJson.push_back(json{
            {"name", ca.name},
            {"eqGainsDb", ca.eqGainsDb},
            {"preampDb", ca.preampDb},
            {"balance", ca.balance},
            {"stereoWidth", ca.stereoWidth},
            {"monoMix", ca.monoMix},
            {"softLimiter", ca.softLimiter}
        });
    }
    return json{
        {"offlineMode", s.offlineMode},
        {"activeTemplate", static_cast<int>(s.activeTemplate)},
        {"activeCustomThemeIndex", s.activeCustomThemeIndex},
        {"customThemes", customThemesJson},
        {"volume", s.volume},
        {"muted", s.muted},
        {"shuffle", s.shuffle},
        {"repeatMode", s.repeatMode},
        {"viewMode", s.viewMode},
        {"uiScale", s.uiScale},
        {"selectedPlaylistId", s.selectedPlaylistId},
        {"lastCacheCleanupEpoch", s.lastCacheCleanupEpoch},
        {"audioPreset", static_cast<int>(s.audioPreset)},
        {"eqGainsDb", s.eqGainsDb},
        {"activeCustomAudioIndex", s.activeCustomAudioIndex},
        {"customAudioProfiles", customAudioJson},
        {"preampDb", s.preampDb},
        {"balance", s.balance},
        {"stereoWidth", s.stereoWidth},
        {"monoMix", s.monoMix},
        {"softLimiter", s.softLimiter},
        {"autoCheckUpdates", s.autoCheckUpdates},
        {"sleepTimer", {
            {"enabled", s.sleepTimer.enabled},
            {"durationEnabled", s.sleepTimer.durationEnabled},
            {"durationMinutes", s.sleepTimer.durationMinutes},
            {"clockEnabled", s.sleepTimer.clockEnabled},
            {"clockHour", s.sleepTimer.clockHour},
            {"clockMinute", s.sleepTimer.clockMinute},
            {"fadeOutOnStop", s.sleepTimer.fadeOutOnStop}
        }}
    };
}

void settingsFromJson(const json& sj, AppSettings& s) {
    if (!sj.is_object()) return;
    s.offlineMode = sj.value("offlineMode", false);
    s.activeTemplate = static_cast<GuiTemplate>(std::clamp(sj.value("activeTemplate", 0), 0, 7));
    s.activeCustomThemeIndex = sj.value("activeCustomThemeIndex", -1);
    s.volume = std::clamp(sj.value("volume", 0.85f), 0.0f, 1.5f);
    s.muted = sj.value("muted", false);
    s.shuffle = sj.value("shuffle", false);
    s.repeatMode = std::clamp(sj.value("repeatMode", 0), 0, 2);
    s.viewMode = std::clamp(sj.value("viewMode", 0), 0, 2);
    s.uiScale = std::clamp(sj.value("uiScale", 1.0f), 0.75f, 1.6f);
    s.selectedPlaylistId = sj.value("selectedPlaylistId", "");
    s.lastCacheCleanupEpoch = sj.value("lastCacheCleanupEpoch", 0LL);
    s.audioPreset = static_cast<AudioPreset>(std::clamp(sj.value("audioPreset", 1), 0, 4));
    if (sj.contains("eqGainsDb") && sj["eqGainsDb"].is_array() && sj["eqGainsDb"].size() == 5) {
        for (size_t i = 0; i < 5; ++i) s.eqGainsDb[i] = sj["eqGainsDb"][i].get<float>();
    }
    s.activeCustomAudioIndex = sj.value("activeCustomAudioIndex", -1);
    s.customAudioProfiles.clear();
    if (sj.contains("customAudioProfiles") && sj["customAudioProfiles"].is_array()) {
        for (const auto& ca : sj["customAudioProfiles"]) {
            CustomAudioProfile prof;
            prof.name = ca.value("name", "Profil Audio");
            if (ca.contains("eqGainsDb") && ca["eqGainsDb"].is_array() && ca["eqGainsDb"].size() == 5) {
                for (size_t i = 0; i < 5; ++i) prof.eqGainsDb[i] = ca["eqGainsDb"][i].get<float>();
            }
            prof.preampDb = ca.value("preampDb", 0.0f);
            prof.balance = ca.value("balance", 0.0f);
            prof.stereoWidth = ca.value("stereoWidth", 1.0f);
            prof.monoMix = ca.value("monoMix", false);
            prof.softLimiter = ca.value("softLimiter", true);
            s.customAudioProfiles.push_back(std::move(prof));
        }
    }
    s.preampDb = sj.value("preampDb", 0.0f);
    s.balance = sj.value("balance", 0.0f);
    s.stereoWidth = sj.value("stereoWidth", 1.0f);
    s.monoMix = sj.value("monoMix", false);
    s.softLimiter = sj.value("softLimiter", true);
    s.autoCheckUpdates = sj.value("autoCheckUpdates", true);

    if (sj.contains("sleepTimer") && sj["sleepTimer"].is_object()) {
        const auto& st = sj["sleepTimer"];
        s.sleepTimer.enabled = st.value("enabled", false);
        s.sleepTimer.durationEnabled = st.value("durationEnabled", true);
        s.sleepTimer.durationMinutes = std::clamp(st.value("durationMinutes", 30), 1, 720);
        s.sleepTimer.clockEnabled = st.value("clockEnabled", false);
        s.sleepTimer.clockHour = std::clamp(st.value("clockHour", 23), 0, 23);
        s.sleepTimer.clockMinute = std::clamp(st.value("clockMinute", 0), 0, 59);
        s.sleepTimer.fadeOutOnStop = st.value("fadeOutOnStop", true);
    }

    s.customThemes.clear();
    if (sj.contains("customThemes") && sj["customThemes"].is_array()) {
        for (const auto& cth : sj["customThemes"]) {
            CustomTheme ct;
            ct.name = cth.value("name", "Custom");
            auto readCol = [&](const char* k, std::array<float, 4>& dst) {
                if (cth.contains(k) && cth[k].is_array() && cth[k].size() == 4) {
                    for (size_t i = 0; i < 4; ++i) dst[i] = cth[k][i].get<float>();
                }
            };
            readCol("bgMain", ct.bgMain);
            readCol("bgSidebar", ct.bgSidebar);
            readCol("bgCard", ct.bgCard);
            readCol("accent", ct.accent);
            readCol("accentSecondary", ct.accentSecondary);
            readCol("textPrimary", ct.textPrimary);
            ct.rounding = cth.value("rounding", 10.0f);
            s.customThemes.push_back(std::move(ct));
        }
    }
}

} // namespace

Platform LibraryManager::detectPlatform(const std::string& url) {
    std::string lower = url;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (lower.find("music.youtube.com") != std::string::npos) return Platform::YouTubeMusic;
    if (lower.find("youtube.com") != std::string::npos || lower.find("youtu.be") != std::string::npos) return Platform::YouTube;
    if (lower.find("tiktok.com") != std::string::npos) return Platform::TikTok;
    return Platform::Local;
}

std::string LibraryManager::sanitizeId(const std::string& raw) {
    std::string out;
    for (unsigned char c : raw) {
        if (std::isalnum(c) || c == '_' || c == '-') out.push_back(static_cast<char>(c));
    }
    return out.empty() ? randomHexId() : out;
}

void LibraryManager::load(const std::string& jsonPath) {
    std::lock_guard<std::mutex> lock(m_mtx);
    m_jsonPath = jsonPath;
    m_playlists.clear();

    std::ifstream ifs(m_jsonPath);
    if (ifs.is_open()) {
        try {
            json root;
            ifs >> root;

            if (root.contains("playlists") && root["playlists"].is_array()) {
                for (const auto& pj : root["playlists"]) {
                    Playlist p;
                    p.id = pj.value("id", randomHexId());
                    p.name = pj.value("name", "Playlist");
                    p.platform = static_cast<Platform>(std::clamp(pj.value("platform", 3), 0, 3));
                    p.sourceUrl = pj.value("sourceUrl", "");
                    p.autoSync = pj.value("autoSync", false);
                    p.autoDownload = pj.value("autoDownload", false);
                    p.preferVideo = pj.value("preferVideo", false);
                    p.favorite = pj.value("favorite", false);
                    p.lastSynced = pj.value("lastSynced", "");
                    if (pj.contains("audioOverride")) p.audioOverride = audioOverrideFromJson(pj["audioOverride"]);
                    if (pj.contains("tracks") && pj["tracks"].is_array()) {
                        for (const auto& tj : pj["tracks"]) {
                            p.tracks.push_back(trackFromJson(tj));
                        }
                    }
                    m_playlists.push_back(std::move(p));
                }
            }
            if (root.contains("settings")) {
                settingsFromJson(root["settings"], m_settings);
            }
        } catch (const std::exception& e) {
            AppLog::instance().add(std::string("[Library] Parse error: ") + e.what());
        }
    }

    ensureDefaultPlaylists();
}

void LibraryManager::ensureDefaultPlaylists() {
    if (m_playlists.empty()) {
        Playlist p;
        p.id = "local_default";
        p.name = "Ma Musique Locale";
        p.platform = Platform::Local;
        p.favorite = true;
        m_playlists.push_back(std::move(p));
        m_settings.selectedPlaylistId = "local_default";
    }
    if (m_settings.selectedPlaylistId.empty() && !m_playlists.empty()) {
        m_settings.selectedPlaylistId = m_playlists.front().id;
    }
}

void LibraryManager::save() const {
    std::lock_guard<std::mutex> lock(m_mtx);
    if (m_jsonPath.empty()) return;

    try {
        fs::path p(m_jsonPath);
        if (p.has_parent_path()) fs::create_directories(p.parent_path());

        json root;
        json playlistsJson = json::array();
        for (const auto& pl : m_playlists) {
            json tracksJson = json::array();
            for (const auto& tr : pl.tracks) tracksJson.push_back(trackToJson(tr));
            playlistsJson.push_back(json{
                {"id", pl.id},
                {"name", pl.name},
                {"platform", static_cast<int>(pl.platform)},
                {"sourceUrl", pl.sourceUrl},
                {"autoSync", pl.autoSync},
                {"autoDownload", pl.autoDownload},
                {"preferVideo", pl.preferVideo},
                {"favorite", pl.favorite},
                {"lastSynced", pl.lastSynced},
                {"audioOverride", audioOverrideToJson(pl.audioOverride)},
                {"tracks", tracksJson}
            });
        }
        root["playlists"] = playlistsJson;
        root["settings"] = settingsToJson(m_settings);

        std::string dump = root.dump(2);
        if (dump == m_lastSavedDump) return;
        std::ofstream ofs(m_jsonPath);
        if (ofs.is_open()) {
            ofs << dump;
            m_lastSavedDump = std::move(dump);
        }
    } catch (const std::exception& e) {
        AppLog::instance().add(std::string("[Library] Save error: ") + e.what());
    }
}

std::vector<Playlist> LibraryManager::playlistsCopy() const {
    std::lock_guard<std::mutex> lock(m_mtx);
    return m_playlists;
}

std::vector<PlaylistSummary> LibraryManager::playlistSummaries() const {
    std::lock_guard<std::mutex> lock(m_mtx);
    std::vector<PlaylistSummary> out;
    out.reserve(m_playlists.size());
    for (const auto& p : m_playlists) {
        out.push_back({ p.id, p.name, p.platform, p.favorite, p.tracks.size() });
    }
    return out;
}

std::optional<Playlist> LibraryManager::getPlaylist(const std::string& playlistId) const {
    std::lock_guard<std::mutex> lock(m_mtx);
    for (const auto& p : m_playlists) {
        if (p.id == playlistId) return p;
    }
    return std::nullopt;
}

std::optional<Track> LibraryManager::getTrack(const std::string& playlistId, const std::string& trackId) const {
    std::lock_guard<std::mutex> lock(m_mtx);
    for (const auto& p : m_playlists) {
        if (p.id == playlistId) {
            for (const auto& t : p.tracks) {
                if (t.id == trackId) return t;
            }
        }
    }
    return std::nullopt;
}

std::string LibraryManager::createPlaylist(const std::string& name, Platform platform, const std::string& sourceUrl,
                                           bool autoSync, bool autoDownload, bool preferVideo) {
    std::lock_guard<std::mutex> lock(m_mtx);
    Playlist p;
    p.id = randomHexId();
    p.name = name.empty() ? "Nouvelle Playlist" : name;
    p.platform = platform;
    p.sourceUrl = sourceUrl;
    p.autoSync = autoSync;
    p.autoDownload = autoDownload;
    p.preferVideo = preferVideo;
    std::string id = p.id;
    m_playlists.push_back(std::move(p));
    return id;
}

void LibraryManager::deletePlaylist(const std::string& playlistId) {
    std::lock_guard<std::mutex> lock(m_mtx);
    for (auto it = m_playlists.begin(); it != m_playlists.end(); ++it) {
        if (it->id == playlistId) {
            m_deletedPlaylists.push_back(*it);
            if (m_deletedPlaylists.size() > 10) m_deletedPlaylists.erase(m_deletedPlaylists.begin());
            m_playlists.erase(it);
            break;
        }
    }
    ensureDefaultPlaylists();
}

bool LibraryManager::canUndoDeletePlaylist() const {
    std::lock_guard<std::mutex> lock(m_mtx);
    return !m_deletedPlaylists.empty();
}

std::string LibraryManager::undoDeletePlaylist() {
    std::lock_guard<std::mutex> lock(m_mtx);
    if (m_deletedPlaylists.empty()) return {};
    Playlist restored = std::move(m_deletedPlaylists.back());
    m_deletedPlaylists.pop_back();
    std::string id = restored.id;
    m_playlists.push_back(std::move(restored));
    return id;
}

void LibraryManager::clearPlaylistLocalFiles(const std::string& playlistId) {
    std::lock_guard<std::mutex> lock(m_mtx);
    for (auto& p : m_playlists) {
        if (p.id == playlistId) {
            for (auto& t : p.tracks) {
                if (!t.localMediaPath.empty() && fs::exists(t.localMediaPath)) {
                    std::error_code ec;
                    fs::remove(t.localMediaPath, ec);
                }
                t.localMediaPath.clear();
                t.downloadState = DownloadState::None;
            }
            return;
        }
    }
}

void LibraryManager::renamePlaylist(const std::string& playlistId, const std::string& newName) {
    if (newName.empty()) return;
    std::lock_guard<std::mutex> lock(m_mtx);
    for (auto& p : m_playlists) {
        if (p.id == playlistId) { p.name = newName; break; }
    }
}

void LibraryManager::togglePlaylistFavorite(const std::string& playlistId) {
    std::lock_guard<std::mutex> lock(m_mtx);
    for (auto& p : m_playlists) {
        if (p.id == playlistId) { p.favorite = !p.favorite; break; }
    }
}

void LibraryManager::reorderPlaylist(const std::string& draggedId, const std::string& targetId) {
    if (draggedId == targetId) return;
    std::lock_guard<std::mutex> lock(m_mtx);
    size_t fromIdx = m_playlists.size(), toIdx = m_playlists.size();
    for (size_t i = 0; i < m_playlists.size(); ++i) {
        if (m_playlists[i].id == draggedId) fromIdx = i;
        if (m_playlists[i].id == targetId) toIdx = i;
    }
    if (fromIdx < m_playlists.size() && toIdx < m_playlists.size()) {
        Playlist item = std::move(m_playlists[fromIdx]);
        m_playlists.erase(m_playlists.begin() + static_cast<ptrdiff_t>(fromIdx));
        m_playlists.insert(m_playlists.begin() + static_cast<ptrdiff_t>(toIdx), std::move(item));
    }
}

void LibraryManager::movePlaylistToPlatform(const std::string& playlistId, Platform plat) {
    std::lock_guard<std::mutex> lock(m_mtx);
    for (auto& p : m_playlists) {
        if (p.id == playlistId) { p.platform = plat; return; }
    }
}

void LibraryManager::setPlaylistOptions(const std::string& playlistId, bool autoSync, bool autoDownload, bool preferVideo) {
    std::lock_guard<std::mutex> lock(m_mtx);
    for (auto& p : m_playlists) {
        if (p.id == playlistId) {
            p.autoSync = autoSync;
            p.autoDownload = autoDownload;
            p.preferVideo = preferVideo;
            return;
        }
    }
}

void LibraryManager::mergeSyncedPlaylist(const std::string& playlistId, const std::string& resolvedName,
                                         const std::vector<Track>& fetchedTracks, const std::string& timestamp) {
    std::lock_guard<std::mutex> lock(m_mtx);
    for (auto& p : m_playlists) {
        if (p.id != playlistId) continue;
        if (!resolvedName.empty() && p.name == "Nouvelle Playlist") p.name = resolvedName;
        p.lastSynced = timestamp;

        std::unordered_map<std::string, Track> existingById;
        for (const auto& t : p.tracks) existingById[t.id] = t;

        std::vector<Track> merged;
        merged.reserve(fetchedTracks.size() + 4);
        for (const auto& ft : fetchedTracks) {
            auto it = existingById.find(ft.id);
            if (it != existingById.end()) {
                Track kept = ft;
                kept.liked = it->second.liked;
                kept.localMediaPath = it->second.localMediaPath;
                kept.localThumbnailPath = it->second.localThumbnailPath;
                kept.downloadState = it->second.downloadState;
                kept.audioOverride = it->second.audioOverride;
                merged.push_back(std::move(kept));
                existingById.erase(it);
            } else {
                merged.push_back(ft);
            }
        }
        // Keep any locally added tracks
        for (const auto& kv : existingById) {
            if (kv.second.platform == Platform::Local || !kv.second.localMediaPath.empty()) {
                merged.push_back(kv.second);
            }
        }
        p.tracks = std::move(merged);
        return;
    }
}

void LibraryManager::addTrackToPlaylist(const std::string& playlistId, const Track& track) {
    std::lock_guard<std::mutex> lock(m_mtx);
    for (auto& p : m_playlists) {
        if (p.id == playlistId) {
            Track t = track;
            if (t.id.empty()) t.id = randomHexId();
            p.tracks.push_back(std::move(t));
            return;
        }
    }
}

void LibraryManager::renameTrack(const std::string& playlistId, const std::string& trackId,
                                 const std::string& newTitle, const std::string& newArtist) {
    std::lock_guard<std::mutex> lock(m_mtx);
    for (auto& p : m_playlists) {
        if (p.id == playlistId) {
            for (auto& t : p.tracks) {
                if (t.id == trackId) {
                    if (!newTitle.empty()) t.title = newTitle;
                    if (!newArtist.empty()) t.artist = newArtist;
                    return;
                }
            }
        }
    }
}

void LibraryManager::moveTrackInPlaylist(const std::string& playlistId, size_t fromIdx, size_t toIdx) {
    std::lock_guard<std::mutex> lock(m_mtx);
    for (auto& p : m_playlists) {
        if (p.id == playlistId && fromIdx < p.tracks.size() && toIdx < p.tracks.size() && fromIdx != toIdx) {
            Track item = std::move(p.tracks[fromIdx]);
            p.tracks.erase(p.tracks.begin() + static_cast<ptrdiff_t>(fromIdx));
            p.tracks.insert(p.tracks.begin() + static_cast<ptrdiff_t>(toIdx), std::move(item));
            return;
        }
    }
}

void LibraryManager::removeTrackFromPlaylist(const std::string& playlistId, const std::string& trackId) {
    std::lock_guard<std::mutex> lock(m_mtx);
    for (auto& p : m_playlists) {
        if (p.id == playlistId) {
            p.tracks.erase(
                std::remove_if(p.tracks.begin(), p.tracks.end(),
                               [&](const Track& t) { return t.id == trackId; }),
                p.tracks.end());
            return;
        }
    }
}

void LibraryManager::clearTrackLocalMedia(const std::string& playlistId, const std::string& trackId) {
    std::lock_guard<std::mutex> lock(m_mtx);
    for (auto& p : m_playlists) {
        if (p.id == playlistId) {
            for (auto& t : p.tracks) {
                if (t.id == trackId) {
                    t.localMediaPath.clear();
                    t.downloadState = DownloadState::None;
                    return;
                }
            }
        }
    }
}

void LibraryManager::addLocalTrack(const std::string& playlistId, const std::string& mediaPath,
                                   const std::string& coverImagePath, const std::string& title,
                                   const std::string& artist, bool isVideo) {
    Track t;
    t.id = randomHexId();
    t.title = title.empty() ? fs::path(mediaPath).stem().string() : title;
    t.artist = artist.empty() ? "Local" : artist;
    t.platform = Platform::Local;
    t.localMediaPath = mediaPath;
    t.localThumbnailPath = coverImagePath;
    t.isVideo = isVideo;
    t.downloadState = DownloadState::Downloaded;
    addTrackToPlaylist(playlistId, t);
}

void LibraryManager::updateTrackDownload(const std::string& playlistId, const std::string& trackId,
                                         DownloadState state, const std::string& localPath) {
    std::lock_guard<std::mutex> lock(m_mtx);
    for (auto& p : m_playlists) {
        if (p.id == playlistId) {
            for (auto& t : p.tracks) {
                if (t.id == trackId) {
                    t.downloadState = state;
                    if (!localPath.empty()) t.localMediaPath = localPath;
                    return;
                }
            }
        }
    }
}

void LibraryManager::updateTrackThumbnail(const std::string& playlistId, const std::string& trackId,
                                          const std::string& localThumbPath) {
    std::lock_guard<std::mutex> lock(m_mtx);
    for (auto& p : m_playlists) {
        if (p.id == playlistId) {
            for (auto& t : p.tracks) {
                if (t.id == trackId) {
                    t.localThumbnailPath = localThumbPath;
                    return;
                }
            }
        }
    }
}

void LibraryManager::toggleTrackLike(const std::string& playlistId, const std::string& trackId) {
    std::lock_guard<std::mutex> lock(m_mtx);
    for (auto& p : m_playlists) {
        if (p.id == playlistId) {
            for (auto& t : p.tracks) {
                if (t.id == trackId) { t.liked = !t.liked; return; }
            }
        }
    }
}

void LibraryManager::setPlaylistAudioOverride(const std::string& playlistId, const AudioOverride& ov) {
    std::lock_guard<std::mutex> lock(m_mtx);
    for (auto& p : m_playlists) {
        if (p.id == playlistId) { p.audioOverride = ov; return; }
    }
}

void LibraryManager::setTrackAudioOverride(const std::string& playlistId, const std::string& trackId, const AudioOverride& ov) {
    std::lock_guard<std::mutex> lock(m_mtx);
    for (auto& p : m_playlists) {
        if (p.id == playlistId) {
            for (auto& t : p.tracks) {
                if (t.id == trackId) { t.audioOverride = ov; return; }
            }
        }
    }
}

AppSettings LibraryManager::settings() const {
    std::lock_guard<std::mutex> lock(m_mtx);
    return m_settings;
}

void LibraryManager::updateSettings(const AppSettings& s) {
    std::lock_guard<std::mutex> lock(m_mtx);
    m_settings = s;
}

bool LibraryManager::exportSettingsToFile(const std::string& path) const {
    std::lock_guard<std::mutex> lock(m_mtx);
    try {
        std::ofstream ofs(path);
        if (!ofs.is_open()) return false;
        ofs << settingsToJson(m_settings).dump(2);
        return true;
    } catch (...) { return false; }
}

bool LibraryManager::importSettingsFromFile(const std::string& path) {
    std::lock_guard<std::mutex> lock(m_mtx);
    try {
        std::ifstream ifs(path);
        if (!ifs.is_open()) return false;
        json j;
        ifs >> j;
        settingsFromJson(j, m_settings);
        return true;
    } catch (...) { return false; }
}

std::string LibraryManager::exportThemeText(const CustomTheme& t) {
    return json{
        {"name", t.name}, {"bgMain", t.bgMain}, {"bgSidebar", t.bgSidebar},
        {"bgCard", t.bgCard}, {"accent", t.accent}, {"accentSecondary", t.accentSecondary},
        {"textPrimary", t.textPrimary}, {"rounding", t.rounding}
    }.dump();
}

std::optional<CustomTheme> LibraryManager::importThemeText(const std::string& txt) {
    try {
        json j = json::parse(txt);
        CustomTheme ct;
        ct.name = j.value("name", "Imported Theme");
        auto rd = [&](const char* k, std::array<float, 4>& dst) {
            if (j.contains(k) && j[k].is_array() && j[k].size() == 4) {
                for (size_t i = 0; i < 4; ++i) dst[i] = j[k][i].get<float>();
            }
        };
        rd("bgMain", ct.bgMain); rd("bgSidebar", ct.bgSidebar); rd("bgCard", ct.bgCard);
        rd("accent", ct.accent); rd("accentSecondary", ct.accentSecondary); rd("textPrimary", ct.textPrimary);
        ct.rounding = j.value("rounding", 10.0f);
        return ct;
    } catch (...) { return std::nullopt; }
}

std::string LibraryManager::exportAudioProfileText(const CustomAudioProfile& a) {
    return json{
        {"name", a.name}, {"eqGainsDb", a.eqGainsDb}, {"preampDb", a.preampDb},
        {"balance", a.balance}, {"stereoWidth", a.stereoWidth},
        {"monoMix", a.monoMix}, {"softLimiter", a.softLimiter}
    }.dump();
}

std::optional<CustomAudioProfile> LibraryManager::importAudioProfileText(const std::string& txt) {
    try {
        json j = json::parse(txt);
        CustomAudioProfile a;
        a.name = j.value("name", "Imported Audio");
        if (j.contains("eqGainsDb") && j["eqGainsDb"].is_array() && j["eqGainsDb"].size() == 5) {
            for (size_t i = 0; i < 5; ++i) a.eqGainsDb[i] = j["eqGainsDb"][i].get<float>();
        }
        a.preampDb = j.value("preampDb", 0.0f);
        a.balance = j.value("balance", 0.0f);
        a.stereoWidth = j.value("stereoWidth", 1.0f);
        a.monoMix = j.value("monoMix", false);
        a.softLimiter = j.value("softLimiter", true);
        return a;
    } catch (...) { return std::nullopt; }
}

bool LibraryManager::offlineMode() const {
    std::lock_guard<std::mutex> lock(m_mtx);
    return m_settings.offlineMode;
}

void LibraryManager::setOfflineMode(bool offline) {
    std::lock_guard<std::mutex> lock(m_mtx);
    m_settings.offlineMode = offline;
}

GuiTemplate LibraryManager::activeTemplate() const {
    std::lock_guard<std::mutex> lock(m_mtx);
    return m_settings.activeTemplate;
}

void LibraryManager::setActiveTemplate(GuiTemplate tpl) {
    std::lock_guard<std::mutex> lock(m_mtx);
    m_settings.activeTemplate = tpl;
}

float LibraryManager::volume() const {
    std::lock_guard<std::mutex> lock(m_mtx);
    return m_settings.volume;
}

void LibraryManager::setVolume(float vol) {
    std::lock_guard<std::mutex> lock(m_mtx);
    m_settings.volume = std::clamp(vol, 0.0f, 1.5f);
}
