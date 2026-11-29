#include "library/LibraryManager.hpp"
#include "ui/AppLog.hpp"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <random>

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

            if (root.contains("settings") && root["settings"].is_object()) {
                const auto& sj = root["settings"];
                m_settings.offlineMode = sj.value("offlineMode", false);
                m_settings.activeTemplate = static_cast<GuiTemplate>(std::clamp(sj.value("activeTemplate", 0), 0, 7));
                m_settings.activeCustomThemeIndex = sj.value("activeCustomThemeIndex", -1);
                m_settings.volume = std::clamp(sj.value("volume", 0.85f), 0.0f, 1.5f);
                m_settings.muted = sj.value("muted", false);
                m_settings.shuffle = sj.value("shuffle", false);
                m_settings.repeatMode = std::clamp(sj.value("repeatMode", 0), 0, 2);
                m_settings.viewMode = std::clamp(sj.value("viewMode", 0), 0, 1);
                m_settings.uiScale = std::clamp(sj.value("uiScale", 1.0f), 0.8f, 1.6f);
                m_settings.selectedPlaylistId = sj.value("selectedPlaylistId", "");
                m_settings.audioPreset = static_cast<AudioPreset>(std::clamp(sj.value("audioPreset", 1), 0, 4));
                if (sj.contains("eqGainsDb") && sj["eqGainsDb"].is_array() && sj["eqGainsDb"].size() == 5) {
                    for (size_t i = 0; i < 5; ++i) m_settings.eqGainsDb[i] = sj["eqGainsDb"][i].get<float>();
                }
                m_settings.preampDb = sj.value("preampDb", 0.0f);
                m_settings.balance = sj.value("balance", 0.0f);
                m_settings.stereoWidth = sj.value("stereoWidth", 1.0f);
                m_settings.monoMix = sj.value("monoMix", false);
                m_settings.softLimiter = sj.value("softLimiter", true);

                if (sj.contains("sleepTimer") && sj["sleepTimer"].is_object()) {
                    const auto& st = sj["sleepTimer"];
                    m_settings.sleepTimer.enabled = st.value("enabled", false);
                    m_settings.sleepTimer.durationEnabled = st.value("durationEnabled", true);
                    m_settings.sleepTimer.durationMinutes = std::clamp(st.value("durationMinutes", 30), 1, 720);
                    m_settings.sleepTimer.clockEnabled = st.value("clockEnabled", false);
                    m_settings.sleepTimer.clockHour = std::clamp(st.value("clockHour", 23), 0, 23);
                    m_settings.sleepTimer.clockMinute = std::clamp(st.value("clockMinute", 0), 0, 59);
                    m_settings.sleepTimer.fadeOutOnStop = st.value("fadeOutOnStop", true);
                }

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
                        m_settings.customThemes.push_back(std::move(ct));
                    }
                }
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

        json customThemesJson = json::array();
        for (const auto& ct : m_settings.customThemes) {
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

        root["settings"] = json{
            {"offlineMode", m_settings.offlineMode},
            {"activeTemplate", static_cast<int>(m_settings.activeTemplate)},
            {"activeCustomThemeIndex", m_settings.activeCustomThemeIndex},
            {"customThemes", customThemesJson},
            {"volume", m_settings.volume},
            {"muted", m_settings.muted},
            {"shuffle", m_settings.shuffle},
            {"repeatMode", m_settings.repeatMode},
            {"viewMode", m_settings.viewMode},
            {"uiScale", m_settings.uiScale},
            {"selectedPlaylistId", m_settings.selectedPlaylistId},
            {"audioPreset", static_cast<int>(m_settings.audioPreset)},
            {"eqGainsDb", m_settings.eqGainsDb},
            {"preampDb", m_settings.preampDb},
            {"balance", m_settings.balance},
            {"stereoWidth", m_settings.stereoWidth},
            {"monoMix", m_settings.monoMix},
            {"softLimiter", m_settings.softLimiter},
            {"sleepTimer", {
                {"enabled", m_settings.sleepTimer.enabled},
                {"durationEnabled", m_settings.sleepTimer.durationEnabled},
                {"durationMinutes", m_settings.sleepTimer.durationMinutes},
                {"clockEnabled", m_settings.sleepTimer.clockEnabled},
                {"clockHour", m_settings.sleepTimer.clockHour},
                {"clockMinute", m_settings.sleepTimer.clockMinute},
                {"fadeOutOnStop", m_settings.sleepTimer.fadeOutOnStop}
            }}
        };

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
    m_playlists.erase(
        std::remove_if(m_playlists.begin(), m_playlists.end(),
                       [&](const Playlist& p) { return p.id == playlistId; }),
        m_playlists.end());
    ensureDefaultPlaylists();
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
