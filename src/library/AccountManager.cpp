#include "library/AccountManager.hpp"

#include <nlohmann/json.hpp>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <iomanip>
#include <sstream>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <shellapi.h>
#include <winhttp.h>
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "winhttp.lib")
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#include <cstdlib>
#endif

namespace fs = std::filesystem;
using json = nlohmann::json;

static constexpr int kOAuthPort = 48921;
static constexpr const char* kOAuthRedirectUri = "http://127.0.0.1:48921/callback";

#ifdef _WIN32
static bool runHiddenCommandLines(const std::string& cmdUtf8, const std::function<void(const std::string&)>& onLine) {
    if (cmdUtf8.empty()) return false;
    int len = MultiByteToWideChar(CP_UTF8, 0, cmdUtf8.c_str(), -1, nullptr, 0);
    if (len <= 0) return false;
    std::wstring wCmd(len - 1, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, cmdUtf8.c_str(), -1, wCmd.data(), len);

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE readPipe = nullptr, writePipe = nullptr;
    if (!CreatePipe(&readPipe, &writePipe, &sa, 0)) return false;
    SetHandleInformation(readPipe, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW | STARTF_USESTDHANDLES;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = writePipe;
    si.hStdError = writePipe;

    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(
        nullptr, wCmd.data(), nullptr, nullptr, TRUE,
        CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi
    );
    CloseHandle(writePipe);

    if (!ok) {
        CloseHandle(readPipe);
        return false;
    }

    std::string lineBuf;
    char buf[2048];
    DWORD bytesRead = 0;
    while (ReadFile(readPipe, buf, sizeof(buf), &bytesRead, nullptr) && bytesRead > 0) {
        lineBuf.append(buf, bytesRead);
        size_t nl = 0;
        while ((nl = lineBuf.find('\n')) != std::string::npos) {
            std::string line = lineBuf.substr(0, nl);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (onLine) onLine(line);
            lineBuf.erase(0, nl + 1);
        }
    }
    if (!lineBuf.empty()) {
        if (lineBuf.back() == '\r') lineBuf.pop_back();
        if (onLine) onLine(lineBuf);
    }

    WaitForSingleObject(pi.hProcess, INFINITE);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(readPipe);
    return true;
}
#endif

static std::string jsonStr(const json& j, const char* key, const std::string& def = "") {
    if (j.contains(key) && j[key].is_string()) {
        return j[key].get<std::string>();
    }
    return def;
}

static double jsonDouble(const json& j, const char* key, double def = 0.0) {
    if (j.contains(key) && j[key].is_number()) {
        return j[key].get<double>();
    }
    return def;
}

static std::string resolveYtDlpExe() {
#ifdef _WIN32
    std::error_code ec;
    if (fs::exists("tools/yt-dlp.exe", ec)) {
        return "\"tools/yt-dlp.exe\"";
    }
    wchar_t exePath[MAX_PATH]{};
    DWORD len = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    if (len > 0 && len < MAX_PATH) {
        fs::path candidate = fs::path(exePath).parent_path() / "tools" / "yt-dlp.exe";
        if (fs::exists(candidate, ec)) {
            std::wstring w = candidate.wstring();
            int utf8Len = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
            if (utf8Len > 1) {
                std::string s(utf8Len - 1, '\0');
                WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, s.data(), utf8Len, nullptr, nullptr);
                return "\"" + s + "\"";
            }
        }
    }
    return "yt-dlp";
#else
    return fs::exists("tools/yt-dlp") ? "\"tools/yt-dlp\"" : "yt-dlp";
#endif
}

AccountManager::~AccountManager() {
    std::lock_guard<std::mutex> lock(m_workerMtx);
    for (auto& t : m_workers) {
        if (t.joinable()) t.detach();
    }
}

std::string AccountManager::statusMessage() const {
    std::lock_guard<std::mutex> lock(m_statusMtx);
    return m_status;
}

void AccountManager::setStatus(const std::string& msg) {
    std::lock_guard<std::mutex> lock(m_statusMtx);
    m_status = msg;
}

void AccountManager::disconnectYouTube() {
    std::lock_guard<std::mutex> lock(m_tokenMtx);
    m_ytAccessToken.clear();
    m_ytTokenExpiresAt = 0;
    setStatus("YouTube déconnecté");
}

std::string AccountManager::urlEncode(const std::string& s) {
    std::ostringstream out;
    out << std::hex << std::uppercase;
    for (unsigned char c : s) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out << static_cast<char>(c);
        } else {
            out << '%' << std::setw(2) << std::setfill('0') << static_cast<int>(c);
        }
    }
    return out.str();
}

void AccountManager::openSystemBrowser(const std::string& url) {
#ifdef _WIN32
    ShellExecuteA(nullptr, "open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#else
    std::string cmd = "xdg-open \"" + url + "\" >/dev/null 2>&1 &";
    std::system(cmd.c_str());
#endif
}

#ifdef _WIN32
static std::wstring toWide(const std::string& s) {
    if (s.empty()) return {};
    int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
    std::wstring w(len > 0 ? len - 1 : 0, L'\0');
    if (len > 0) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), len);
    return w;
}

static bool winHttpRequest(const std::string& method, const std::string& url,
                           const std::wstring& extraHeaders, const std::string& body,
                           std::string& outResponse, std::string& outErr) {
    std::wstring wUrl = toWide(url);
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256]{};
    wchar_t path[2048]{};
    uc.lpszHostName = host;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 2048;

    if (!WinHttpCrackUrl(wUrl.c_str(), 0, 0, &uc)) {
        outErr = "URL invalide";
        return false;
    }

    HINTERNET hSession = WinHttpOpen(L"StreamPulse/1.5", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                     WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) { outErr = "WinHttpOpen échoué"; return false; }

    HINTERNET hConnect = WinHttpConnect(hSession, uc.lpszHostName, uc.nPort, 0);
    if (!hConnect) { WinHttpCloseHandle(hSession); outErr = "WinHttpConnect échoué"; return false; }

    DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    std::wstring wMethod = toWide(method);
    HINTERNET hReq = WinHttpOpenRequest(hConnect, wMethod.c_str(), uc.lpszUrlPath, nullptr,
                                        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!hReq) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        outErr = "WinHttpOpenRequest échoué";
        return false;
    }

    BOOL ok = WinHttpSendRequest(
        hReq,
        extraHeaders.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : extraHeaders.c_str(),
        extraHeaders.empty() ? 0 : static_cast<DWORD>(extraHeaders.size()),
        body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(body.data()),
        static_cast<DWORD>(body.size()),
        static_cast<DWORD>(body.size()),
        0
    );

    if (!ok || !WinHttpReceiveResponse(hReq, nullptr)) {
        outErr = "Requête HTTP échouée";
        WinHttpCloseHandle(hReq);
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        return false;
    }

    DWORD statusCode = 0;
    DWORD statusSize = sizeof(statusCode);
    WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX);

    outResponse.clear();
    DWORD avail = 0;
    while (WinHttpQueryDataAvailable(hReq, &avail) && avail > 0) {
        std::string chunk(avail, '\0');
        DWORD readBytes = 0;
        if (WinHttpReadData(hReq, chunk.data(), avail, &readBytes) && readBytes > 0) {
            outResponse.append(chunk.data(), readBytes);
        }
    }

    WinHttpCloseHandle(hReq);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);

    if (statusCode < 200 || statusCode >= 300) {
        outErr = "HTTP " + std::to_string(statusCode) + ": " + outResponse.substr(0, 200);
        return false;
    }
    return true;
}
#endif

bool AccountManager::httpPostForm(const std::string& url, const std::string& body,
                                  std::string& outResponse, std::string& outErr) {
#ifdef _WIN32
    return winHttpRequest("POST", url, L"Content-Type: application/x-www-form-urlencoded\r\n", body, outResponse, outErr);
#else
    std::string cmd = "curl -sS -X POST -H \"Content-Type: application/x-www-form-urlencoded\" --data \"" + body + "\" \"" + url + "\"";
    FILE* pipe = popen(cmd.c_str(), "r");
    if (!pipe) { outErr = "curl indisponible"; return false; }
    outResponse.clear();
    char buf[4096];
    while (fgets(buf, sizeof(buf), pipe)) outResponse += buf;
    int rc = pclose(pipe);
    if (rc != 0) { outErr = "curl POST échoué"; return false; }
    return true;
#endif
}

bool AccountManager::httpGetBearer(const std::string& url, const std::string& bearerToken,
                                   std::string& outResponse, std::string& outErr) {
#ifdef _WIN32
    std::wstring hdr = L"Authorization: Bearer " + toWide(bearerToken) + L"\r\n";
    return winHttpRequest("GET", url, hdr, "", outResponse, outErr);
#else
    std::string cmd = "curl -sS -H \"Authorization: Bearer " + bearerToken + "\" \"" + url + "\"";
    FILE* pipe = popen(cmd.c_str(), "r");
    if (!pipe) { outErr = "curl indisponible"; return false; }
    outResponse.clear();
    char buf[4096];
    while (fgets(buf, sizeof(buf), pipe)) outResponse += buf;
    int rc = pclose(pipe);
    if (rc != 0) { outErr = "curl GET échoué"; return false; }
    return true;
#endif
}

bool AccountManager::ensureYouTubeAccessToken(const std::string& clientId, const std::string& clientSecret,
                                              const std::string& refreshToken, std::string& outErr) {
    auto nowSec = std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    {
        std::lock_guard<std::mutex> lock(m_tokenMtx);
        if (!m_ytAccessToken.empty() && nowSec + 60 < m_ytTokenExpiresAt) {
            return true;
        }
    }
    if (clientId.empty() || refreshToken.empty()) {
        outErr = "Compte YouTube non connecté (Client ID ou Refresh Token manquant)";
        return false;
    }

    std::string body = "client_id=" + urlEncode(clientId) +
                       "&refresh_token=" + urlEncode(refreshToken) +
                       "&grant_type=refresh_token";
    if (!clientSecret.empty()) {
        body += "&client_secret=" + urlEncode(clientSecret);
    }

    std::string resp;
    if (!httpPostForm("https://oauth2.googleapis.com/token", body, resp, outErr)) {
        return false;
    }

    try {
        auto j = json::parse(resp);
        std::string access = j.value("access_token", "");
        int expiresIn = j.value("expires_in", 3600);
        if (access.empty()) {
            outErr = "Réponse OAuth sans access_token";
            return false;
        }
        std::lock_guard<std::mutex> lock(m_tokenMtx);
        m_ytAccessToken = access;
        m_ytTokenExpiresAt = nowSec + expiresIn;
        return true;
    } catch (...) {
        outErr = "JSON OAuth invalide";
        return false;
    }
}

void AccountManager::startYouTubeOAuthAsync(
    const std::string& clientId,
    const std::string& clientSecret,
    std::function<void(bool ok, const std::string& refreshToken, const std::string& error)> cb) {
    if (m_busy.exchange(true)) {
        if (cb) cb(false, "", "Opération déjà en cours");
        return;
    }
    setStatus("Ouverture du navigateur pour connexion YouTube...");

    std::lock_guard<std::mutex> lock(m_workerMtx);
    m_workers.emplace_back([this, clientId, clientSecret, cb]() {
        std::string err;
        std::string refreshToken;
        bool ok = false;

        if (clientId.empty()) {
            err = "Renseigne ton Google OAuth Client ID dans les paramètres Comptes.";
        } else {
#ifdef _WIN32
            WSADATA wsa{};
            WSAStartup(MAKEWORD(2, 2), &wsa);
            SOCKET srv = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            int opt = 1;
            setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&opt), sizeof(opt));
#else
            int srv = socket(AF_INET, SOCK_STREAM, 0);
            int opt = 1;
            setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
#endif
            sockaddr_in addr{};
            addr.sin_family = AF_INET;
            addr.sin_port = htons(kOAuthPort);
            addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);

            if (bind(srv, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0 && listen(srv, 1) == 0) {
                std::string authUrl =
                    "https://accounts.google.com/o/oauth2/v2/auth?response_type=code"
                    "&client_id=" + urlEncode(clientId) +
                    "&redirect_uri=" + urlEncode(kOAuthRedirectUri) +
                    "&scope=" + urlEncode("https://www.googleapis.com/auth/youtube.readonly") +
                    "&access_type=offline&prompt=consent";
                openSystemBrowser(authUrl);
                setStatus("En attente de validation Google dans le navigateur...");

                // Wait up to 120s for callback
                fd_set fds;
                FD_ZERO(&fds);
                FD_SET(srv, &fds);
                timeval tv{};
                tv.tv_sec = 120;
                int sel = select(static_cast<int>(srv) + 1, &fds, nullptr, nullptr, &tv);
                std::string authCode;
                if (sel > 0) {
                    auto cli = accept(srv, nullptr, nullptr);
                    char buf[4096]{};
                    int n = static_cast<int>(recv(cli, buf, sizeof(buf) - 1, 0));
                    if (n > 0) {
                        std::string req(buf, n);
                        size_t pos = req.find("code=");
                        if (pos != std::string::npos) {
                            pos += 5;
                            size_t end = req.find_first_of("& \r\n", pos);
                            authCode = req.substr(pos, end - pos);
                        }
                    }
                    const char* html =
                        "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nConnection: close\r\n\r\n"
                        "<html><body style='background:#111;color:#fff;font-family:sans-serif;text-align:center;padding:40px'>"
                        "<h2>StreamPulse - Connexion YouTube reussie !</h2>"
                        "<p>Tu peux fermer cet onglet et revenir dans StreamPulse.</p></body></html>";
                    send(cli, html, static_cast<int>(std::strlen(html)), 0);
#ifdef _WIN32
                    closesocket(cli);
#else
                    close(cli);
#endif
                } else {
                    err = "Délai dépassé (120s) en attendant la connexion Google.";
                }

#ifdef _WIN32
                closesocket(srv);
                WSACleanup();
#else
                close(srv);
#endif

                if (!authCode.empty()) {
                    setStatus("Échange du code OAuth YouTube...");
                    std::string body = "code=" + authCode +
                                       "&client_id=" + urlEncode(clientId) +
                                       "&redirect_uri=" + urlEncode(kOAuthRedirectUri) +
                                       "&grant_type=authorization_code";
                    if (!clientSecret.empty()) {
                        body += "&client_secret=" + urlEncode(clientSecret);
                    }
                    std::string resp;
                    if (httpPostForm("https://oauth2.googleapis.com/token", body, resp, err)) {
                        try {
                            auto j = json::parse(resp);
                            std::string access = j.value("access_token", "");
                            refreshToken = j.value("refresh_token", "");
                            int expiresIn = j.value("expires_in", 3600);
                            if (!access.empty()) {
                                auto nowSec = std::chrono::duration_cast<std::chrono::seconds>(
                                    std::chrono::system_clock::now().time_since_epoch()).count();
                                std::lock_guard<std::mutex> tlock(m_tokenMtx);
                                m_ytAccessToken = access;
                                m_ytTokenExpiresAt = nowSec + expiresIn;
                                ok = true;
                                setStatus("YouTube connecté !");
                            } else {
                                err = "Aucun access_token reçu.";
                            }
                        } catch (...) {
                            err = "Réponse JSON OAuth invalide.";
                        }
                    }
                }
            } else {
                err = "Impossible d'ouvrir le port local 48921 pour OAuth.";
#ifdef _WIN32
                closesocket(srv);
                WSACleanup();
#else
                close(srv);
#endif
            }
        }

        if (!ok && !err.empty()) setStatus("Erreur YouTube : " + err);
        m_busy.store(false);
        if (cb) cb(ok, refreshToken, err);
    });
}

void AccountManager::fetchYouTubePlaylistsAsync(
    const std::string& clientId,
    const std::string& clientSecret,
    const std::string& refreshToken,
    std::function<void(bool ok, const std::vector<RemotePlaylist>& playlists, const std::string& error)> cb) {
    if (m_busy.exchange(true)) {
        if (cb) cb(false, {}, "Opération déjà en cours");
        return;
    }
    setStatus("Chargement de tes playlists YouTube (privées & likes)...");

    std::lock_guard<std::mutex> lock(m_workerMtx);
    m_workers.emplace_back([this, clientId, clientSecret, refreshToken, cb]() {
        std::vector<RemotePlaylist> out;
        std::string err;
        bool ok = ensureYouTubeAccessToken(clientId, clientSecret, refreshToken, err);
        if (ok) {
            // Always add Liked Videos ("LL") first
            RemotePlaylist likes;
            likes.id = "LL";
            likes.title = "Vidéos likées (YouTube)";
            likes.privacyStatus = "likes";
            likes.itemCount = 0;
            likes.platform = Platform::YouTube;
            out.push_back(likes);

            std::string token;
            {
                std::lock_guard<std::mutex> tlock(m_tokenMtx);
                token = m_ytAccessToken;
            }
            std::string resp;
            if (httpGetBearer("https://www.googleapis.com/youtube/v3/playlists?part=snippet,contentDetails,status&mine=true&maxResults=50",
                              token, resp, err)) {
                try {
                    auto j = json::parse(resp);
                    if (j.contains("items") && j["items"].is_array()) {
                        for (const auto& item : j["items"]) {
                            RemotePlaylist rp;
                            rp.id = item.value("id", "");
                            if (item.contains("snippet")) {
                                rp.title = item["snippet"].value("title", "Playlist");
                            }
                            if (item.contains("status")) {
                                rp.privacyStatus = item["status"].value("privacyStatus", "private");
                            }
                            if (item.contains("contentDetails")) {
                                rp.itemCount = item["contentDetails"].value("itemCount", 0);
                            }
                            rp.platform = Platform::YouTube;
                            if (!rp.id.empty()) out.push_back(std::move(rp));
                        }
                    }
                    setStatus("Playlists YouTube chargées (" + std::to_string(out.size()) + ")");
                } catch (...) {
                    ok = false;
                    err = "Réponse JSON YouTube invalide";
                }
            } else {
                ok = false;
            }
        }
        if (!ok && !err.empty()) setStatus("Erreur : " + err);
        m_busy.store(false);
        if (cb) cb(ok, out, err);
    });
}

void AccountManager::fetchYouTubePlaylistTracksAsync(
    const std::string& clientId,
    const std::string& clientSecret,
    const std::string& refreshToken,
    const std::string& playlistId,
    std::function<void(bool ok, const std::vector<Track>& tracks, const std::string& error)> cb) {
    if (m_busy.exchange(true)) {
        if (cb) cb(false, {}, "Opération déjà en cours");
        return;
    }
    setStatus("Chargement des titres de la playlist...");

    std::lock_guard<std::mutex> lock(m_workerMtx);
    m_workers.emplace_back([this, clientId, clientSecret, refreshToken, playlistId, cb]() {
        std::vector<Track> tracks;
        std::string err;
        bool ok = ensureYouTubeAccessToken(clientId, clientSecret, refreshToken, err);
        if (ok) {
            std::string token;
            {
                std::lock_guard<std::mutex> tlock(m_tokenMtx);
                token = m_ytAccessToken;
            }
            std::string url = "https://www.googleapis.com/youtube/v3/playlistItems?part=snippet,contentDetails&maxResults=50&playlistId=" + urlEncode(playlistId);
            std::string resp;
            if (httpGetBearer(url, token, resp, err)) {
                try {
                    auto j = json::parse(resp);
                    if (j.contains("items") && j["items"].is_array()) {
                        for (const auto& item : j["items"]) {
                            const auto& sn = item["snippet"];
                            std::string vidId;
                            if (item.contains("contentDetails")) {
                                vidId = item["contentDetails"].value("videoId", "");
                            }
                            if (vidId.empty() && sn.contains("resourceId")) {
                                vidId = sn["resourceId"].value("videoId", "");
                            }
                            if (vidId.empty()) continue;

                            Track t;
                            t.id = "yt_" + vidId;
                            t.title = normalizeUtf8Display(sn.value("title", "Untitled"));
                            t.artist = normalizeUtf8Display(sn.value("videoOwnerChannelTitle", sn.value("channelTitle", "YouTube")));
                            t.platform = Platform::YouTube;
                            t.sourceUrl = "https://www.youtube.com/watch?v=" + vidId;
                            if (sn.contains("thumbnails") && sn["thumbnails"].contains("medium")) {
                                t.thumbnailUrl = sn["thumbnails"]["medium"].value("url", "");
                            }
                            tracks.push_back(std::move(t));
                        }
                    }
                    setStatus(std::to_string(tracks.size()) + " titres prêts à sélectionner manuellement");
                } catch (...) {
                    ok = false;
                    err = "JSON playlistItems invalide";
                }
            } else {
                ok = false;
            }
        }
        if (!ok && !err.empty()) setStatus("Erreur : " + err);
        m_busy.store(false);
        if (cb) cb(ok, tracks, err);
    });
}

std::vector<DetectedBrowserProfile> AccountManager::detectInstalledBrowserProfiles() {
    std::vector<DetectedBrowserProfile> found;
    auto addGeckoRoot = [&](const std::string& label, const fs::path& profilesDir) {
        std::error_code ec;
        if (!fs::exists(profilesDir, ec) || !fs::is_directory(profilesDir, ec)) return;
        for (const auto& entry : fs::directory_iterator(profilesDir, ec)) {
            if (!entry.is_directory(ec)) continue;
            fs::path cookiesDb = entry.path() / "cookies.sqlite";
            if (fs::exists(cookiesDb, ec)) {
                DetectedBrowserProfile p;
                p.displayName = label + " (" + entry.path().filename().string() + ")";
                p.ytDlpSpec = "firefox:" + entry.path().string();
                found.push_back(std::move(p));
            }
        }
    };
    auto addChromiumIfExists = [&](const std::string& label, const std::string& ytName, const fs::path& userDataDir) {
        std::error_code ec;
        if (fs::exists(userDataDir, ec) && fs::is_directory(userDataDir, ec)) {
            DetectedBrowserProfile p;
            p.displayName = label;
            p.ytDlpSpec = ytName + ":" + userDataDir.string();
            found.push_back(std::move(p));
        }
    };

#ifdef _WIN32
    const char* appData = std::getenv("APPDATA");
    const char* localAppData = std::getenv("LOCALAPPDATA");
    if (appData && appData[0]) {
        fs::path ad(appData);
        addGeckoRoot("Zen Browser", ad / "zen" / "Profiles");
        addGeckoRoot("Firefox", ad / "Mozilla" / "Firefox" / "Profiles");
        addGeckoRoot("LibreWolf", ad / "LibreWolf" / "Profiles");
        addGeckoRoot("Floorp", ad / "Floorp" / "Profiles");
        addGeckoRoot("Waterfox", ad / "Waterfox" / "Profiles");
        addChromiumIfExists("Opera", "opera", ad / "Opera Software" / "Opera Stable");
        addChromiumIfExists("Opera GX", "opera", ad / "Opera Software" / "Opera GX Stable");
    }
    if (localAppData && localAppData[0]) {
        fs::path lad(localAppData);
        addChromiumIfExists("Brave", "brave", lad / "BraveSoftware" / "Brave-Browser" / "User Data");
        addChromiumIfExists("Chrome", "chrome", lad / "Google" / "Chrome" / "User Data");
        addChromiumIfExists("Edge", "edge", lad / "Microsoft" / "Edge" / "User Data");
        addChromiumIfExists("Vivaldi", "vivaldi", lad / "Vivaldi" / "User Data");
    }
#else
    const char* home = std::getenv("HOME");
    if (home && home[0]) {
        fs::path h(home);
        addGeckoRoot("Zen Browser", h / ".zen");
        addGeckoRoot("Firefox", h / ".mozilla" / "firefox");
        addGeckoRoot("LibreWolf", h / ".librewolf");
        addGeckoRoot("Floorp", h / ".floorp");
        addChromiumIfExists("Brave", "brave", h / ".config" / "BraveSoftware" / "Brave-Browser");
        addChromiumIfExists("Chrome", "chrome", h / ".config" / "google-chrome");
        addChromiumIfExists("Chromium", "chromium", h / ".config" / "chromium");
        addChromiumIfExists("Edge", "edge", h / ".config" / "microsoft-edge");
        addChromiumIfExists("Vivaldi", "vivaldi", h / ".config" / "vivaldi");
    }
#endif

    // Always offer manual cookies.txt at the end
    found.push_back({ "Fichier cookies.txt (manuel)", "file" });
    return found;
}

void AccountManager::fetchYouTubeCookiePlaylistsAsync(
    const std::string& cookiesBrowserSpec,
    const std::string& cookiesFile,
    std::function<void(bool ok, const std::vector<RemotePlaylist>& playlists, const std::string& error)> cb) {
    if (m_busy.exchange(true)) {
        if (cb) cb(false, {}, "Opération déjà en cours");
        return;
    }
    setStatus("Détection douce de tes playlists YouTube (anti-flag)...");

    std::lock_guard<std::mutex> lock(m_workerMtx);
    m_workers.emplace_back([this, cookiesBrowserSpec, cookiesFile, cb]() {
        std::vector<RemotePlaylist> out;
        std::string err;

        // Always include Liked Videos ("LL")
        RemotePlaylist likes;
        likes.id = "LL";
        likes.title = "Vidéos likées (YouTube)";
        likes.privacyStatus = "likes";
        likes.platform = Platform::YouTube;
        out.push_back(likes);

        std::string ytdlp = resolveYtDlpExe();
        std::string cookieArg;
        if (!cookiesFile.empty() && fs::exists(cookiesFile)) {
            cookieArg = "--cookies \"" + cookiesFile + "\"";
        } else if (!cookiesBrowserSpec.empty() && cookiesBrowserSpec != "none" && cookiesBrowserSpec != "file") {
            cookieArg = "--cookies-from-browser \"" + cookiesBrowserSpec + "\"";
        }

        // Gentle rate-limited query (--sleep-requests 1.5) to avoid flagging the account
        std::string cmd = ytdlp + " --flat-playlist --dump-json --sleep-requests 1.5 --retries 2 --no-warnings --playlist-end 30 " +
                          cookieArg + " \"https://www.youtube.com/feed/playlists\"";
        auto parsePlaylistLine = [&](const std::string& line) {
            if (line.empty() || line[0] != '{') return;
            try {
                auto j = json::parse(line);
                std::string id = jsonStr(j, "id");
                std::string title = jsonStr(j, "title");
                if (id.empty() || title.empty()) return;
                RemotePlaylist rp;
                rp.id = id;
                rp.title = normalizeUtf8Display(title);
                rp.privacyStatus = "compte";
                rp.platform = Platform::YouTube;
                out.push_back(std::move(rp));
            } catch (...) {}
        };

#ifdef _WIN32
        runHiddenCommandLines(cmd, parsePlaylistLine);
#else
        cmd += " 2>&1";
        FILE* pipe = popen(cmd.c_str(), "r");
        if (pipe) {
            char buf[8192];
            while (fgets(buf, sizeof(buf), pipe)) {
                parsePlaylistLine(std::string(buf));
            }
            pclose(pipe);
        }
#endif

        setStatus(std::to_string(out.size()) + " playlist(s) détectée(s) — clique sur une playlist pour choisir les titres");
        m_busy.store(false);
        if (cb) cb(true, out, err);
    });
}

void AccountManager::fetchYouTubeCookieTracksAsync(
    const std::string& playlistUrlOrLL,
    const std::string& cookiesBrowser,
    const std::string& cookiesFile,
    int maxItems,
    std::function<void(bool ok, const std::vector<Track>& tracks, const std::string& error)> cb) {
    if (m_busy.exchange(true)) {
        if (cb) cb(false, {}, "Opération déjà en cours");
        return;
    }
    setStatus("Chargement YouTube via session navigateur...");

    std::lock_guard<std::mutex> lock(m_workerMtx);
    m_workers.emplace_back([this, playlistUrlOrLL, cookiesBrowser, cookiesFile, maxItems, cb]() {
        std::vector<Track> tracks;
        std::string err;
        bool ok = false;

        std::string target = playlistUrlOrLL;
        if (target.empty() || target == "LL") {
            target = "https://www.youtube.com/playlist?list=LL";
        } else if (target.find("http") != 0) {
            target = "https://www.youtube.com/playlist?list=" + target;
        }

        std::string ytdlp = resolveYtDlpExe();
        std::string cookieArg;
        if (!cookiesFile.empty() && fs::exists(cookiesFile)) {
            cookieArg = "--cookies \"" + cookiesFile + "\"";
        } else if (!cookiesBrowser.empty() && cookiesBrowser != "none" && cookiesBrowser != "file") {
            cookieArg = "--cookies-from-browser \"" + cookiesBrowser + "\"";
        }

        // Polite throttling (--sleep-requests 1.5) to avoid account flags
        std::string cmd = ytdlp + " --flat-playlist --dump-json --sleep-requests 1.5 --retries 2 --no-warnings --playlist-end " +
                          std::to_string(std::clamp(maxItems, 5, 200)) + " " +
                          cookieArg + " \"" + target + "\"";
        std::string lastErrLine;
        std::string lastNonJsonLine;
        auto parseYtLine = [&](std::string line) {
            if (line.empty()) return;
            if (line[0] != '{') {
                while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
                if (!line.empty()) lastNonJsonLine = line;
                if (line.find("ERROR:") != std::string::npos) {
                    lastErrLine = line;
                }
                return;
            }
            try {
                auto j = json::parse(line);
                std::string id = jsonStr(j, "id");
                if (id.empty()) return;
                Track t;
                t.id = "yt_" + id;
                t.title = normalizeUtf8Display(jsonStr(j, "title", "Untitled"));
                std::string artist = jsonStr(j, "channel");
                if (artist.empty()) artist = jsonStr(j, "uploader", "YouTube");
                t.artist = normalizeUtf8Display(artist);
                t.platform = Platform::YouTube;
                t.sourceUrl = "https://www.youtube.com/watch?v=" + id;
                t.durationSec = jsonDouble(j, "duration", 0.0);
                t.thumbnailUrl = jsonStr(j, "thumbnail");
                tracks.push_back(std::move(t));
            } catch (...) {}
        };

#ifdef _WIN32
        bool launched = runHiddenCommandLines(cmd, parseYtLine);
#else
        cmd += " 2>&1";
        FILE* pipe = popen(cmd.c_str(), "r");
        bool launched = (pipe != nullptr);
        if (pipe) {
            char buf[8192];
            while (fgets(buf, sizeof(buf), pipe)) {
                parseYtLine(std::string(buf));
            }
            pclose(pipe);
        }
#endif
        if (!launched) {
            err = "Impossible de lancer yt-dlp.";
        } else {
            ok = !tracks.empty();
            if (!ok) {
                if (!lastErrLine.empty()) err = lastErrLine;
                else if (!lastNonJsonLine.empty()) err = lastNonJsonLine;
                else err = "Aucun titre YouTube trouvé. Vérifie ta session sur ce navigateur.";
            } else {
                setStatus(std::to_string(tracks.size()) + " titres YouTube prêts à sélectionner");
            }
        }

        if (!ok && !err.empty()) setStatus("Erreur YouTube : " + err);
        m_busy.store(false);
        if (cb) cb(ok, tracks, err);
    });
}

void AccountManager::fetchTikTokTracksAsync(
    const std::string& urlOrUsername,
    const std::string& cookiesBrowser,
    const std::string& cookiesFile,
    int maxItems,
    std::function<void(bool ok, const std::vector<Track>& tracks, const std::string& error)> cb) {
    if (m_busy.exchange(true)) {
        if (cb) cb(false, {}, "Opération déjà en cours");
        return;
    }
    setStatus("Récupération TikTok (via cookies, sans WebView)...");

    std::lock_guard<std::mutex> lock(m_workerMtx);
    m_workers.emplace_back([this, urlOrUsername, cookiesBrowser, cookiesFile, maxItems, cb]() {
        std::vector<Track> tracks;
        std::string err;
        bool ok = false;

        std::string target = urlOrUsername;
        if (!target.empty() && target.find("http") != 0) {
            if (target[0] != '@') target = "@" + target;
            target = "https://www.tiktok.com/" + target;
        }

        if (target.empty()) {
            err = "Entre ton @username TikTok ou l'URL d'une collection/likes.";
        } else {
            std::string ytdlp = resolveYtDlpExe();
            std::string cookieArg;
            if (!cookiesFile.empty() && fs::exists(cookiesFile)) {
                cookieArg = "--cookies \"" + cookiesFile + "\"";
            } else if (!cookiesBrowser.empty() && cookiesBrowser != "none" && cookiesBrowser != "file") {
                cookieArg = "--cookies-from-browser \"" + cookiesBrowser + "\"";
            }

            // Polite throttling (--sleep-requests 2.0) so TikTok does not flag the account
            std::string cmd = ytdlp + " --flat-playlist --dump-json --sleep-requests 2.0 --retries 2 --no-warnings --playlist-end " +
                              std::to_string(std::clamp(maxItems, 5, 200)) + " " +
                              cookieArg + " \"" + target + "\"";
            std::string lastErrLine;
            std::string lastNonJsonLine;
            auto parseTtLine = [&](std::string line) {
                if (line.empty()) return;
                if (line[0] != '{') {
                    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
                    if (!line.empty()) lastNonJsonLine = line;
                    if (line.find("ERROR:") != std::string::npos) {
                        lastErrLine = line;
                    }
                    return;
                }
                try {
                    auto j = json::parse(line);
                    Track t;
                    std::string id = jsonStr(j, "id");
                    t.id = "tt_" + (id.empty() ? std::to_string(tracks.size()) : id);
                    std::string rawTitle = jsonStr(j, "title");
                    if (rawTitle.empty()) rawTitle = jsonStr(j, "description", "TikTok");
                    extractHashtags(normalizeUtf8Display(rawTitle), t.title, t.tags);
                    std::string artist = jsonStr(j, "uploader");
                    if (artist.empty()) artist = jsonStr(j, "creator", "TikTok");
                    t.artist = normalizeUtf8Display(artist);
                    t.platform = Platform::TikTok;
                    std::string srcUrl = jsonStr(j, "url");
                    if (srcUrl.empty()) srcUrl = jsonStr(j, "webpage_url");
                    t.sourceUrl = srcUrl;
                    t.durationSec = jsonDouble(j, "duration", 0.0);
                    t.thumbnailUrl = jsonStr(j, "thumbnail");
                    if (t.thumbnailUrl.empty() && j.contains("thumbnails") && j["thumbnails"].is_array() && !j["thumbnails"].empty()) {
                        t.thumbnailUrl = jsonStr(j["thumbnails"][0], "url");
                    }
                    if (!t.sourceUrl.empty()) {
                        tracks.push_back(std::move(t));
                    }
                } catch (...) {}
            };

#ifdef _WIN32
            bool launched = runHiddenCommandLines(cmd, parseTtLine);
#else
            cmd += " 2>&1";
            FILE* pipe = popen(cmd.c_str(), "r");
            bool launched = (pipe != nullptr);
            if (pipe) {
                char buf[8192];
                while (fgets(buf, sizeof(buf), pipe)) {
                    parseTtLine(std::string(buf));
                }
                pclose(pipe);
            }
#endif
            if (!launched) {
                err = "Impossible de lancer yt-dlp.";
            } else {
                ok = !tracks.empty();
                if (!ok) {
                    if (!lastErrLine.empty()) err = lastErrLine;
                    else if (!lastNonJsonLine.empty()) err = lastNonJsonLine;
                    else err = "Aucun titre TikTok récupéré. Vérifie tes cookies navigateur ou cookies.txt.";
                } else {
                    setStatus(std::to_string(tracks.size()) + " titres TikTok prêts à sélectionner");
                }
            }
        }

        if (!ok && !err.empty()) setStatus("Erreur TikTok : " + err);
        m_busy.store(false);
        if (cb) cb(ok, tracks, err);
    });
}
