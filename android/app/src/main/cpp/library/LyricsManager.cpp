#include "library/LyricsManager.hpp"
#include "library/LibraryManager.hpp"
#include "platform/AndroidBridge.hpp"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>

namespace fs = std::filesystem;
using json = nlohmann::json;

std::string LyricsManager::urlEncode(const std::string& s) {
    std::string out;
    out.reserve(s.size() * 2);
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else if (c == ' ') {
            out.push_back('+');
        } else {
            char buf[4];
            std::snprintf(buf, sizeof(buf), "%%%02X", c);
            out += buf;
        }
    }
    return out;
}

void LyricsManager::parseLrc(const std::string& lrc, bool synced) {
    std::vector<LyricLine> parsed;
    std::istringstream iss(lrc);
    std::string line;
    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (synced && !line.empty() && line[0] == '[') {
            auto close = line.find(']');
            if (close != std::string::npos) {
                std::string ts = line.substr(1, close - 1);
                std::string txt = line.substr(close + 1);
                if (!txt.empty() && txt[0] == ' ') txt.erase(0, 1);
                int mm = 0;
                double ss = 0.0;
                if (std::sscanf(ts.c_str(), "%d:%lf", &mm, &ss) == 2) {
                    parsed.push_back({ static_cast<double>(mm) * 60.0 + ss, txt });
                    continue;
                }
            }
        }
        if (!line.empty()) parsed.push_back({ -1.0, line });
    }
    std::lock_guard<std::mutex> lock(m_mtx);
    m_lines = std::move(parsed);
    m_synced = synced && !m_lines.empty();
    m_status = m_lines.empty() ? "Aucune parole trouvée" : (m_synced ? "Paroles synchronisées" : "Paroles");
}

void LyricsManager::fetchForTrackAsync(const std::string& trackId, const std::string& title,
                                       const std::string& artist, double durationSec, bool offlineMode) {
    uint64_t seq = ++m_requestSeq;
    {
        std::lock_guard<std::mutex> lock(m_mtx);
        m_currentTrackId = trackId;
        m_lines.clear();
        m_synced = false;
        m_status = "Chargement des paroles...";
    }
    m_loading.store(true);

    std::thread([this, seq, trackId, title, artist, durationSec, offlineMode]() {
        std::string safeId = LibraryManager::sanitizeId(trackId);
        std::string cacheBase = AndroidBridge::cacheDir().empty() ? "/data/local/tmp" : AndroidBridge::cacheDir();
        fs::path lrcDir = fs::path(cacheBase) / "lyrics";
        fs::path lrcPath = lrcDir / (safeId + ".lrc");
        fs::path txtPath = lrcDir / (safeId + ".txt");

        if (fs::exists(lrcPath)) {
            std::ifstream ifs(lrcPath);
            std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
            if (!content.empty() && seq == m_requestSeq.load()) {
                parseLrc(content, true);
                m_loading.store(false);
                return;
            }
        }
        if (fs::exists(txtPath)) {
            std::ifstream ifs(txtPath);
            std::string content((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
            if (!content.empty() && seq == m_requestSeq.load()) {
                parseLrc(content, false);
                m_loading.store(false);
                return;
            }
        }

        if (offlineMode) {
            if (seq == m_requestSeq.load()) {
                std::lock_guard<std::mutex> lock(m_mtx);
                m_status = "Hors ligne (aucune parole en cache)";
            }
            m_loading.store(false);
            return;
        }

        std::string url = "https://lrclib.net/api/get?track_name=" + urlEncode(title);
        if (!artist.empty() && artist != "Local") url += "&artist_name=" + urlEncode(artist);
        if (durationSec > 1.0) url += "&duration=" + std::to_string(static_cast<int>(durationSec));

        HttpResponse r = AndroidBridge::httpGet(url);
        if (r.statusCode != 200 || r.body.empty()) {
            std::string searchUrl = "https://lrclib.net/api/search?q=" + urlEncode(title + " " + artist);
            r = AndroidBridge::httpGet(searchUrl);
        }

        if (seq != m_requestSeq.load()) {
            m_loading.store(false);
            return;
        }

        try {
            json j = json::parse(r.body);
            if (j.is_array() && !j.empty()) j = j[0];
            if (j.is_object()) {
                std::string syncedLyrics = j.value("syncedLyrics", "");
                std::string plainLyrics = j.value("plainLyrics", "");
                fs::create_directories(lrcDir);
                if (!syncedLyrics.empty()) {
                    std::ofstream ofs(lrcPath);
                    ofs << syncedLyrics;
                    parseLrc(syncedLyrics, true);
                    m_loading.store(false);
                    return;
                }
                if (!plainLyrics.empty()) {
                    std::ofstream ofs(txtPath);
                    ofs << plainLyrics;
                    parseLrc(plainLyrics, false);
                    m_loading.store(false);
                    return;
                }
            }
        } catch (...) {}

        std::lock_guard<std::mutex> lock(m_mtx);
        m_status = "Aucune parole trouvée";
        m_loading.store(false);
    }).detach();
}

bool LyricsManager::hasLyrics() const {
    std::lock_guard<std::mutex> lock(m_mtx);
    return !m_lines.empty();
}

bool LyricsManager::isSynced() const {
    std::lock_guard<std::mutex> lock(m_mtx);
    return m_synced;
}

std::vector<LyricLine> LyricsManager::linesCopy() const {
    std::lock_guard<std::mutex> lock(m_mtx);
    return m_lines;
}

int LyricsManager::activeIndex(double positionSec) const {
    std::lock_guard<std::mutex> lock(m_mtx);
    if (!m_synced || m_lines.empty()) return -1;
    int idx = -1;
    for (int i = 0; i < static_cast<int>(m_lines.size()); ++i) {
        if (m_lines[i].timeSec >= 0.0 && m_lines[i].timeSec <= positionSec + 0.15) {
            idx = i;
        }
    }
    return idx;
}

std::string LyricsManager::statusText() const {
    std::lock_guard<std::mutex> lock(m_mtx);
    return m_status;
}
