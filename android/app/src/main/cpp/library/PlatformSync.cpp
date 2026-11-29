#include "library/PlatformSync.hpp"
#include "platform/AndroidBridge.hpp"
#include "ui/AppLog.hpp"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <cctype>
#include <ctime>
#include <filesystem>
#include <unordered_set>

namespace fs = std::filesystem;
using json = nlohmann::json;

namespace {

std::string urlEncode(const std::string& s) {
    std::string out;
    out.reserve(s.size() * 2);
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') out.push_back(static_cast<char>(c));
        else if (c == ' ') out.push_back('+');
        else {
            char buf[4];
            std::snprintf(buf, sizeof(buf), "%%%02X", c);
            out += buf;
        }
    }
    return out;
}

std::string extractYoutubeVideoId(const std::string& urlOrId) {
    if (urlOrId.size() == 11 && urlOrId.find('/') == std::string::npos) return urlOrId;
    auto vpos = urlOrId.find("v=");
    if (vpos != std::string::npos) {
        std::string sub = urlOrId.substr(vpos + 2);
        auto amp = sub.find('&');
        if (amp != std::string::npos) sub = sub.substr(0, amp);
        if (sub.size() >= 11) return sub.substr(0, 11);
    }
    auto shortPos = urlOrId.find("youtu.be/");
    if (shortPos != std::string::npos) {
        std::string sub = urlOrId.substr(shortPos + 9);
        auto q = sub.find('?');
        if (q != std::string::npos) sub = sub.substr(0, q);
        if (sub.size() >= 11) return sub.substr(0, 11);
    }
    return {};
}

std::string extractYoutubePlaylistId(const std::string& url) {
    auto pos = url.find("list=");
    if (pos == std::string::npos) return {};
    std::string sub = url.substr(pos + 5);
    auto amp = sub.find('&');
    if (amp != std::string::npos) sub = sub.substr(0, amp);
    return sub;
}

std::string currentTimestamp() {
    std::time_t now = std::time(nullptr);
    std::tm tm{};
    localtime_r(&now, &tm);
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d",
                  tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min);
    return std::string(buf);
}

void collectVideoRenderers(const json& node, std::vector<Track>& out, int limit, Platform plat) {
    if (static_cast<int>(out.size()) >= limit) return;
    if (node.is_object()) {
        if (node.contains("videoRenderer") && node["videoRenderer"].is_object()) {
            const auto& vr = node["videoRenderer"];
            std::string vid = vr.value("videoId", "");
            if (!vid.empty()) {
                Track t;
                t.id = vid;
                t.platform = plat;
                t.sourceUrl = "https://www.youtube.com/watch?v=" + vid;
                if (vr.contains("title") && vr["title"].contains("runs") && !vr["title"]["runs"].empty()) {
                    t.title = vr["title"]["runs"][0].value("text", "Unknown");
                }
                if (vr.contains("ownerText") && vr["ownerText"].contains("runs") && !vr["ownerText"]["runs"].empty()) {
                    t.artist = vr["ownerText"]["runs"][0].value("text", "YouTube");
                } else if (vr.contains("shortBylineText") && vr["shortBylineText"].contains("runs") && !vr["shortBylineText"]["runs"].empty()) {
                    t.artist = vr["shortBylineText"]["runs"][0].value("text", "YouTube");
                }
                if (vr.contains("thumbnail") && vr["thumbnail"].contains("thumbnails") && !vr["thumbnail"]["thumbnails"].empty()) {
                    t.thumbnailUrl = vr["thumbnail"]["thumbnails"].back().value("url", "");
                }
                out.push_back(std::move(t));
                return;
            }
        }
        if (node.contains("playlistVideoRenderer") && node["playlistVideoRenderer"].is_object()) {
            const auto& vr = node["playlistVideoRenderer"];
            std::string vid = vr.value("videoId", "");
            if (!vid.empty()) {
                Track t;
                t.id = vid;
                t.platform = plat;
                t.sourceUrl = "https://www.youtube.com/watch?v=" + vid;
                if (vr.contains("title") && vr["title"].contains("runs") && !vr["title"]["runs"].empty()) {
                    t.title = vr["title"]["runs"][0].value("text", "Unknown");
                }
                if (vr.contains("shortBylineText") && vr["shortBylineText"].contains("runs") && !vr["shortBylineText"]["runs"].empty()) {
                    t.artist = vr["shortBylineText"]["runs"][0].value("text", "YouTube");
                }
                if (vr.contains("thumbnail") && vr["thumbnail"].contains("thumbnails") && !vr["thumbnail"]["thumbnails"].empty()) {
                    t.thumbnailUrl = vr["thumbnail"]["thumbnails"].back().value("url", "");
                }
                out.push_back(std::move(t));
                return;
            }
        }
        for (auto it = node.begin(); it != node.end(); ++it) {
            collectVideoRenderers(it.value(), out, limit, plat);
        }
    } else if (node.is_array()) {
        for (const auto& el : node) {
            collectVideoRenderers(el, out, limit, plat);
        }
    }
}

} // namespace

PlatformSync::PlatformSync(LibraryManager& library) : m_library(library) {}
PlatformSync::~PlatformSync() { stop(); }

void PlatformSync::start() {
    if (m_running.exchange(true)) return;
    m_fastWorker = std::thread(&PlatformSync::fastWorkerLoop, this);
    m_syncWorker = std::thread(&PlatformSync::syncWorkerLoop, this);
    m_dlWorker = std::thread(&PlatformSync::dlWorkerLoop, this);
}

void PlatformSync::stop() {
    if (!m_running.exchange(false)) return;
    m_cancelDownloads.store(true);
    m_fastQueue.cv.notify_all();
    m_syncQueue.cv.notify_all();
    m_dlQueue.cv.notify_all();
    if (m_fastWorker.joinable()) m_fastWorker.join();
    if (m_syncWorker.joinable()) m_syncWorker.join();
    if (m_dlWorker.joinable()) m_dlWorker.join();
}

void PlatformSync::setStatus(const std::string& msg) {
    std::lock_guard<std::mutex> lock(m_statusMutex);
    m_statusMsg = msg;
}

std::string PlatformSync::statusMessage() const {
    std::lock_guard<std::mutex> lock(m_statusMutex);
    return m_statusMsg;
}

std::string PlatformSync::latestVersion() const {
    std::lock_guard<std::mutex> lock(m_updateMutex);
    return m_latestVersion;
}

std::string PlatformSync::updateUrl() const {
    std::lock_guard<std::mutex> lock(m_updateMutex);
    return m_updateUrl;
}

std::string PlatformSync::updateStatus() const {
    std::lock_guard<std::mutex> lock(m_updateMutex);
    return m_updateStatus;
}

void PlatformSync::refreshNetworkStatusAsync() {
    m_fastQueue.push({ TaskType::CheckNetwork });
}

void PlatformSync::checkUpdatesAsync() {
    m_fastQueue.push({ TaskType::CheckUpdates });
}

void PlatformSync::syncPlaylistAsync(const std::string& playlistId) {
    Task t;
    t.type = TaskType::SyncPlaylist;
    t.playlistId = playlistId;
    m_syncQueue.push(std::move(t));
}

void PlatformSync::syncAllAutoPlaylistsAsync() {
    for (const auto& pl : m_library.playlistsCopy()) {
        if (pl.autoSync && !pl.sourceUrl.empty()) {
            syncPlaylistAsync(pl.id);
        }
    }
}

void PlatformSync::hydrateMissingThumbnailsAsync() {
    m_syncQueue.push({ TaskType::HydrateThumbnails });
}

void PlatformSync::cleanupOrphanCacheAsync() {
    m_syncQueue.push({ TaskType::CleanupCache });
}

void PlatformSync::queueDownload(const std::string& playlistId, const std::string& trackId, bool asVideo) {
    auto tr = m_library.getTrack(playlistId, trackId);
    if (!tr) return;
    queueDirectDownload(*tr, playlistId, asVideo);
}

void PlatformSync::queueDirectDownload(const Track& track, const std::string& playlistId, bool asVideo) {
    {
        std::lock_guard<std::mutex> lock(m_dlMutex);
        for (const auto& d : m_downloads) {
            if (d.trackId == track.id && (d.state == DownloadState::Queued || d.state == DownloadState::Downloading)) {
                return;
            }
        }
        DownloadItem item;
        item.playlistId = playlistId;
        item.trackId = track.id;
        item.title = track.title;
        item.artist = track.artist;
        item.sourceUrl = track.sourceUrl;
        item.platform = track.platform;
        item.asVideo = asVideo;
        item.state = DownloadState::Queued;
        m_downloads.push_back(std::move(item));
    }
    m_library.updateTrackDownload(playlistId, track.id, DownloadState::Queued);

    Task t;
    t.type = TaskType::DownloadTrack;
    t.playlistId = playlistId;
    t.trackId = track.id;
    t.url = track.sourceUrl;
    t.platform = track.platform;
    t.asVideo = asVideo;
    m_dlQueue.push(std::move(t));
}

void PlatformSync::reinstallTrack(const std::string& playlistId, const Track& track, bool asVideo) {
    m_library.clearTrackLocalMedia(playlistId, track.id);
    queueDirectDownload(track, playlistId, asVideo);
}

void PlatformSync::queuePlaylistDownload(const std::string& playlistId, bool asVideo) {
    auto pl = m_library.getPlaylist(playlistId);
    if (!pl) return;
    for (const auto& t : pl->tracks) {
        if (t.downloadState != DownloadState::Downloaded && !t.sourceUrl.empty()) {
            queueDirectDownload(t, playlistId, asVideo);
        }
    }
}

void PlatformSync::retryFailedDownloads() {
    std::vector<DownloadItem> failed;
    {
        std::lock_guard<std::mutex> lock(m_dlMutex);
        for (auto& d : m_downloads) {
            if (d.state == DownloadState::Failed) {
                d.state = DownloadState::Queued;
                d.errorMsg.clear();
                failed.push_back(d);
            }
        }
    }
    for (const auto& d : failed) {
        Task t;
        t.type = TaskType::DownloadTrack;
        t.playlistId = d.playlistId;
        t.trackId = d.trackId;
        t.url = d.sourceUrl;
        t.platform = d.platform;
        t.asVideo = d.asVideo;
        m_dlQueue.push(std::move(t));
    }
}

void PlatformSync::cancelAllDownloads() {
    m_cancelDownloads.store(true);
    std::lock_guard<std::mutex> lock(m_dlMutex);
    for (auto& d : m_downloads) {
        if (d.state == DownloadState::Queued || d.state == DownloadState::Downloading) {
            d.state = DownloadState::Failed;
            d.errorMsg = "Annulé";
        }
    }
}

std::vector<DownloadItem> PlatformSync::downloadsSnapshot() const {
    std::lock_guard<std::mutex> lock(m_dlMutex);
    return m_downloads;
}

void PlatformSync::clearCompletedDownloads() {
    std::lock_guard<std::mutex> lock(m_dlMutex);
    m_downloads.erase(
        std::remove_if(m_downloads.begin(), m_downloads.end(),
                       [](const DownloadItem& d) { return d.state == DownloadState::Downloaded; }),
        m_downloads.end());
}

void PlatformSync::updateDownloadItem(const std::string& trackId, const std::function<void(DownloadItem&)>& fn) {
    std::lock_guard<std::mutex> lock(m_dlMutex);
    for (auto& d : m_downloads) {
        if (d.trackId == trackId) { fn(d); break; }
    }
}

void PlatformSync::resolveDirectStreamAsync(const Track& track, StreamResolvedCb cb) {
    uint64_t seq = ++m_latestStreamSeq;
    Task t;
    t.type = TaskType::ResolveStream;
    t.trackId = track.id;
    t.url = track.sourceUrl;
    t.platform = track.platform;
    t.asVideo = track.isVideo;
    t.streamCb = std::move(cb);
    t.seq = seq;
    m_fastQueue.push(std::move(t));
}

void PlatformSync::searchPlatformAsync(Platform platform, const std::string& queryOrUrl, int limit, SearchCb cb) {
    Task t;
    t.type = TaskType::SearchPlatform;
    t.platform = platform;
    t.url = queryOrUrl;
    t.searchLimit = limit;
    t.searchCb = std::move(cb);
    m_fastQueue.push(std::move(t));
}

std::string PlatformSync::resolveStreamSync(const Track& track, bool asVideo, std::string& errOut) {
    if (!track.localMediaPath.empty() && fs::exists(track.localMediaPath)) {
        return track.localMediaPath;
    }

    {
        std::lock_guard<std::mutex> lock(m_streamCacheMutex);
        auto it = m_streamCache.find(track.id);
        if (it != m_streamCache.end() && !it->second.empty()) return it->second;
    }

    if (track.platform == Platform::TikTok) {
        HttpResponse r = AndroidBridge::httpGet("https://www.tikwm.com/api/?url=" + urlEncode(track.sourceUrl));
        try {
            json j = json::parse(r.body);
            if (j.contains("data") && j["data"].is_object()) {
                std::string stream = asVideo ? j["data"].value("play", "") : j["data"].value("music", "");
                if (stream.empty()) stream = j["data"].value("play", "");
                if (!stream.empty()) {
                    std::lock_guard<std::mutex> lock(m_streamCacheMutex);
                    m_streamCache[track.id] = stream;
                    return stream;
                }
            }
        } catch (...) {}
        errOut = "Impossible de résoudre le flux TikTok";
        return {};
    }

    std::string vid = extractYoutubeVideoId(track.sourceUrl);
    if (vid.empty()) vid = extractYoutubeVideoId(track.id);
    if (vid.empty()) {
        errOut = "ID vidéo YouTube introuvable";
        return {};
    }

    json payload = {
        {"videoId", vid},
        {"context", {
            {"client", {
                {"clientName", "ANDROID"},
                {"clientVersion", "19.29.37"},
                {"androidSdkVersion", 34},
                {"hl", "fr"},
                {"gl", "FR"}
            }}
        }}
    };

    HttpResponse r = AndroidBridge::httpPost(
        "https://www.youtube.com/youtubei/v1/player?prettyPrint=false",
        payload.dump(),
        {{"Content-Type", "application/json"}}
    );

    try {
        json j = json::parse(r.body);
        if (j.contains("streamingData") && j["streamingData"].contains("adaptiveFormats")) {
            std::string bestUrl;
            int bestBitrate = -1;
            for (const auto& fmt : j["streamingData"]["adaptiveFormats"]) {
                std::string mime = fmt.value("mimeType", "");
                std::string url = fmt.value("url", "");
                if (url.empty()) continue;
                bool isAudio = mime.find("audio/") == 0;
                if (!asVideo && isAudio) {
                    int br = fmt.value("bitrate", 0);
                    if (br > bestBitrate) { bestBitrate = br; bestUrl = url; }
                } else if (asVideo && mime.find("video/mp4") == 0) {
                    int br = fmt.value("bitrate", 0);
                    if (br > bestBitrate) { bestBitrate = br; bestUrl = url; }
                }
            }
            if (!bestUrl.empty()) {
                std::lock_guard<std::mutex> lock(m_streamCacheMutex);
                m_streamCache[track.id] = bestUrl;
                return bestUrl;
            }
        }
    } catch (...) {}

    errOut = "Flux YouTube indisponible";
    return {};
}

std::vector<Track> PlatformSync::searchYouTubeSync(const std::string& queryOrUrl, int limit, bool musicMode, std::string& errOut) {
    std::vector<Track> results;
    Platform plat = musicMode ? Platform::YouTubeMusic : Platform::YouTube;

    std::string directVid = extractYoutubeVideoId(queryOrUrl);
    if (!directVid.empty() && queryOrUrl.find("list=") == std::string::npos) {
        HttpResponse oembed = AndroidBridge::httpGet("https://www.youtube.com/oembed?format=json&url=" + urlEncode(queryOrUrl));
        Track t;
        t.id = directVid;
        t.platform = plat;
        t.sourceUrl = "https://www.youtube.com/watch?v=" + directVid;
        t.title = "YouTube Video";
        t.artist = "YouTube";
        t.thumbnailUrl = "https://i.ytimg.com/vi/" + directVid + "/hqdefault.jpg";
        try {
            json j = json::parse(oembed.body);
            t.title = j.value("title", t.title);
            t.artist = j.value("author_name", t.artist);
            t.thumbnailUrl = j.value("thumbnail_url", t.thumbnailUrl);
        } catch (...) {}
        results.push_back(std::move(t));
        return results;
    }

    json payload = {
        {"query", queryOrUrl},
        {"context", {
            {"client", {
                {"clientName", "WEB"},
                {"clientVersion", "2.20240726.00.00"},
                {"hl", "fr"},
                {"gl", "FR"}
            }}
        }}
    };

    HttpResponse r = AndroidBridge::httpPost(
        "https://www.youtube.com/youtubei/v1/search?prettyPrint=false",
        payload.dump(),
        {{"Content-Type", "application/json"}}
    );

    if (r.statusCode != 200 || r.body.empty()) {
        errOut = "Erreur réseau YouTube";
        return results;
    }

    try {
        json j = json::parse(r.body);
        collectVideoRenderers(j, results, limit, plat);
    } catch (...) {
        errOut = "Erreur d'analyse YouTube";
    }
    return results;
}

std::vector<Track> PlatformSync::searchTikTokSync(const std::string& queryOrUrl, int limit, std::string& errOut) {
    std::vector<Track> results;
    if (queryOrUrl.find("tiktok.com") != std::string::npos) {
        HttpResponse r = AndroidBridge::httpGet("https://www.tikwm.com/api/?url=" + urlEncode(queryOrUrl));
        try {
            json j = json::parse(r.body);
            if (j.contains("data") && j["data"].is_object()) {
                const auto& d = j["data"];
                Track t;
                t.id = d.value("id", LibraryManager::sanitizeId(queryOrUrl));
                t.platform = Platform::TikTok;
                t.sourceUrl = queryOrUrl;
                t.title = d.value("title", "TikTok Audio");
                if (d.contains("author") && d["author"].is_object()) {
                    t.artist = d["author"].value("nickname", "TikTok");
                }
                t.thumbnailUrl = d.value("cover", "");
                t.isVideo = true;
                results.push_back(std::move(t));
                return results;
            }
        } catch (...) {}
    } else {
        HttpResponse r = AndroidBridge::httpGet("https://www.tikwm.com/api/feed/search?keywords=" + urlEncode(queryOrUrl) + "&count=" + std::to_string(limit));
        try {
            json j = json::parse(r.body);
            if (j.contains("data") && j["data"].contains("videos") && j["data"]["videos"].is_array()) {
                for (const auto& d : j["data"]["videos"]) {
                    Track t;
                    t.id = d.value("video_id", "");
                    if (t.id.empty()) continue;
                    t.platform = Platform::TikTok;
                    t.sourceUrl = "https://www.tiktok.com/@user/video/" + t.id;
                    t.title = d.value("title", "TikTok");
                    if (d.contains("author") && d["author"].is_object()) {
                        t.artist = d["author"].value("nickname", "TikTok");
                    }
                    t.thumbnailUrl = d.value("cover", "");
                    t.isVideo = true;
                    results.push_back(std::move(t));
                }
                return results;
            }
        } catch (...) {}
    }
    errOut = "Aucun résultat TikTok";
    return results;
}

void PlatformSync::fastWorkerLoop() {
    while (m_running.load()) {
        Task task;
        {
            std::unique_lock<std::mutex> lock(m_fastQueue.mtx);
            m_fastQueue.cv.wait(lock, [&] { return !m_running.load() || !m_fastQueue.q.empty(); });
            if (!m_running.load()) break;
            task = std::move(m_fastQueue.q.front());
            m_fastQueue.q.pop();
        }
        ++m_activeTasks;
        if (task.type == TaskType::CheckNetwork) {
            m_networkAvailable.store(AndroidBridge::isNetworkAvailable());
        } else if (task.type == TaskType::CheckUpdates) {
            HttpResponse r = AndroidBridge::httpGet("https://api.github.com/repos/poupou-cheater/music-player-poupou/releases/latest");
            try {
                json j = json::parse(r.body);
                std::string tag = j.value("tag_name", "");
                if (!tag.empty()) {
                    std::lock_guard<std::mutex> lock(m_updateMutex);
                    m_latestVersion = tag;
                    m_updateStatus = "Dernière version : " + tag;
                }
            } catch (...) {}
        } else if (task.type == TaskType::ResolveStream) {
            if (task.seq == m_latestStreamSeq.load()) {
                Track tr;
                tr.id = task.trackId;
                tr.sourceUrl = task.url;
                tr.platform = task.platform;
                tr.isVideo = task.asVideo;
                std::string err;
                std::string stream = resolveStreamSync(tr, task.asVideo, err);
                if (task.streamCb) task.streamCb(!stream.empty(), stream, err);
            }
        } else if (task.type == TaskType::SearchPlatform) {
            std::string err;
            std::vector<Track> res = (task.platform == Platform::TikTok)
                ? searchTikTokSync(task.url, task.searchLimit, err)
                : searchYouTubeSync(task.url, task.searchLimit, task.platform == Platform::YouTubeMusic, err);
            if (task.searchCb) task.searchCb(!res.empty(), res, err);
        }
        --m_activeTasks;
    }
}

void PlatformSync::syncWorkerLoop() {
    while (m_running.load()) {
        Task task;
        {
            std::unique_lock<std::mutex> lock(m_syncQueue.mtx);
            m_syncQueue.cv.wait(lock, [&] { return !m_running.load() || !m_syncQueue.q.empty(); });
            if (!m_running.load()) break;
            task = std::move(m_syncQueue.q.front());
            m_syncQueue.q.pop();
        }
        ++m_activeTasks;
        if (task.type == TaskType::SyncPlaylist) {
            auto pl = m_library.getPlaylist(task.playlistId);
            if (pl && !pl->sourceUrl.empty()) {
                setStatus("Sync : " + pl->name);
                std::string listId = extractYoutubePlaylistId(pl->sourceUrl);
                if (!listId.empty()) {
                    json payload = {
                        {"browseId", "VL" + listId},
                        {"context", {{"client", {{"clientName", "WEB"}, {"clientVersion", "2.20240726.00.00"}, {"hl", "fr"}, {"gl", "FR"}}}}}
                    };
                    HttpResponse r = AndroidBridge::httpPost("https://www.youtube.com/youtubei/v1/browse?prettyPrint=false",
                                                             payload.dump(), {{"Content-Type", "application/json"}});
                    std::vector<Track> fetched;
                    try {
                        json j = json::parse(r.body);
                        collectVideoRenderers(j, fetched, 200, pl->platform);
                    } catch (...) {}
                    if (!fetched.empty()) {
                        m_library.mergeSyncedPlaylist(pl->id, pl->name, fetched, currentTimestamp());
                        m_library.save();
                        if (pl->autoDownload) queuePlaylistDownload(pl->id, pl->preferVideo);
                    }
                }
                setStatus("Ready");
            }
        } else if (task.type == TaskType::HydrateThumbnails) {
            std::string cacheBase = AndroidBridge::cacheDir().empty() ? "/data/local/tmp" : AndroidBridge::cacheDir();
            fs::path thumbDir = fs::path(cacheBase) / "thumbnails";
            fs::create_directories(thumbDir);
            for (const auto& pl : m_library.playlistsCopy()) {
                for (const auto& tr : pl.tracks) {
                    if (!m_running.load()) break;
                    if (!tr.thumbnailUrl.empty() && (tr.localThumbnailPath.empty() || !fs::exists(tr.localThumbnailPath))) {
                        fs::path dst = thumbDir / (LibraryManager::sanitizeId(tr.id) + ".jpg");
                        if (AndroidBridge::downloadFile(tr.thumbnailUrl, dst.string())) {
                            m_library.updateTrackThumbnail(pl.id, tr.id, dst.string());
                        }
                    }
                }
            }
            m_library.save();
        } else if (task.type == TaskType::CleanupCache) {
            std::unordered_set<std::string> validThumbs;
            for (const auto& pl : m_library.playlistsCopy()) {
                for (const auto& tr : pl.tracks) {
                    if (!tr.localThumbnailPath.empty()) validThumbs.insert(tr.localThumbnailPath);
                }
            }
            std::string cacheBase = AndroidBridge::cacheDir().empty() ? "/data/local/tmp" : AndroidBridge::cacheDir();
            fs::path thumbDir = fs::path(cacheBase) / "thumbnails";
            if (fs::exists(thumbDir)) {
                for (const auto& entry : fs::directory_iterator(thumbDir)) {
                    if (entry.is_regular_file() && validThumbs.find(entry.path().string()) == validThumbs.end()) {
                        std::error_code ec;
                        fs::remove(entry.path(), ec);
                    }
                }
            }
        }
        --m_activeTasks;
    }
}

void PlatformSync::dlWorkerLoop() {
    while (m_running.load()) {
        Task task;
        {
            std::unique_lock<std::mutex> lock(m_dlQueue.mtx);
            m_dlQueue.cv.wait(lock, [&] { return !m_running.load() || !m_dlQueue.q.empty(); });
            if (!m_running.load()) break;
            task = std::move(m_dlQueue.q.front());
            m_dlQueue.q.pop();
        }
        ++m_activeTasks;
        m_cancelDownloads.store(false);
        updateDownloadItem(task.trackId, [](DownloadItem& d) { d.state = DownloadState::Downloading; d.progressPct = 10.0f; });
        m_library.updateTrackDownload(task.playlistId, task.trackId, DownloadState::Downloading);

        Track tr;
        tr.id = task.trackId;
        tr.sourceUrl = task.url;
        tr.platform = task.platform;
        tr.isVideo = task.asVideo;

        std::string err;
        std::string streamUrl = resolveStreamSync(tr, task.asVideo, err);
        if (streamUrl.empty() || m_cancelDownloads.load()) {
            updateDownloadItem(task.trackId, [&](DownloadItem& d) { d.state = DownloadState::Failed; d.errorMsg = err; });
            m_library.updateTrackDownload(task.playlistId, task.trackId, DownloadState::Failed);
            --m_activeTasks;
            continue;
        }

        std::string filesBase = AndroidBridge::filesDir().empty() ? "/data/local/tmp" : AndroidBridge::filesDir();
        fs::path dlDir = fs::path(filesBase) / "downloads";
        fs::create_directories(dlDir);
        std::string ext = task.asVideo ? ".mp4" : ".m4a";
        fs::path outPath = dlDir / (LibraryManager::sanitizeId(task.trackId) + ext);

        updateDownloadItem(task.trackId, [](DownloadItem& d) { d.progressPct = 50.0f; });
        if (AndroidBridge::downloadFile(streamUrl, outPath.string())) {
            updateDownloadItem(task.trackId, [&](DownloadItem& d) {
                d.state = DownloadState::Downloaded;
                d.progressPct = 100.0f;
                d.outputPath = outPath.string();
            });
            m_library.updateTrackDownload(task.playlistId, task.trackId, DownloadState::Downloaded, outPath.string());
            m_library.save();
        } else {
            updateDownloadItem(task.trackId, [](DownloadItem& d) {
                d.state = DownloadState::Failed;
                d.errorMsg = "Échec du téléchargement";
            });
            m_library.updateTrackDownload(task.playlistId, task.trackId, DownloadState::Failed);
        }
        --m_activeTasks;
    }
}
