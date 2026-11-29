#include "ui/AppUI.hpp"
#include "ui/AppLog.hpp"
#include "ui/ImageLoader.hpp"
#include "stb_image.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <random>

namespace fs = std::filesystem;

namespace {

std::string formatTime(double sec) {
    if (sec < 0.0) sec = 0.0;
    int total = static_cast<int>(sec);
    int h = total / 3600;
    int m = (total % 3600) / 60;
    int s = total % 60;
    char buf[32];
    if (h > 0) std::snprintf(buf, sizeof(buf), "%d:%02d:%02d", h, m, s);
    else std::snprintf(buf, sizeof(buf), "%d:%02d", m, s);
    return std::string(buf);
}

float easeOutCubic(float t) {
    t = std::clamp(t, 0.0f, 1.0f);
    return 1.0f - std::pow(1.0f - t, 3.0f);
}

} // namespace

AppUI::AppUI(IconStore& icons, LibraryManager& library, PlatformSync& sync, LyricsManager& lyrics,
             MediaPlayer& player, PlatformBridge bridge)
    : m_icons(icons), m_library(library), m_sync(sync), m_lyrics(lyrics), m_player(player), m_bridge(std::move(bridge)) {}

AppUI::~AppUI() {
    shutdown();
}

void AppUI::init(float dpVal) {
    m_dp = dpVal;
    AppSettings st = m_library.settings();
    m_selectedPlaylistId = st.selectedPlaylistId;
    m_shuffle = st.shuffle;
    m_repeatMode = st.repeatMode;

    m_player.setVolume(st.volume);
    m_player.setMuted(st.muted);
    m_player.setEqGains(st.eqGainsDb);
    m_player.setAudioMixer(st.preampDb, st.balance, st.stereoWidth, st.monoMix, st.softLimiter);

    createDefaultCover();
    applyPaletteStyle(activePalette(), m_dp);
    m_appliedStyleDp = m_dp;
}

void AppUI::shutdown() {
    m_coverTexture.destroy();
    m_defaultCoverTexture.destroy();
    m_thumbCache.clear();
    m_library.save();
}

ImTextureID AppUI::getTrackThumb(const Track& t) {
    if (t.localThumbnailPath.empty() || !fs::exists(t.localThumbnailPath)) return 0;
    auto it = m_thumbCache.find(t.localThumbnailPath);
    if (it != m_thumbCache.end()) return it->second.imguiId();
    std::vector<uint8_t> rgba;
    uint32_t w = 0, h = 0;
    if (loadImageRGBA(t.localThumbnailPath, rgba, w, h, 256)) {
        GLTexture tex;
        if (tex.createFromRGBA(rgba.data(), w, h)) {
            ImTextureID id = tex.imguiId();
            m_thumbCache[t.localThumbnailPath] = std::move(tex);
            return id;
        }
    }
    return 0;
}

TemplatePalette AppUI::activePalette() const {
    AppSettings st = m_library.settings();
    if (st.activeCustomThemeIndex >= 0 &&
        st.activeCustomThemeIndex < static_cast<int>(st.customThemes.size())) {
        return paletteFromCustom(st.customThemes[st.activeCustomThemeIndex]);
    }
    return getTemplatePalette(st.activeTemplate);
}

void AppUI::handleTouchScroll(bool horizontal) {
    if (!ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) return;
    if (ImGui::IsMouseDragging(ImGuiMouseButton_Left, dp(8.0f))) {
        m_wasDragging = true;
        ImVec2 delta = ImGui::GetIO().MouseDelta;
        if (horizontal) {
            ImGui::SetScrollX(ImGui::GetScrollX() - delta.x);
        } else {
            ImGui::SetScrollY(ImGui::GetScrollY() - delta.y);
        }
    }
}

void AppUI::createDefaultCover() {
    constexpr int W = 128;
    constexpr int H = 128;
    std::vector<uint8_t> px(W * H * 4, 0);
    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            size_t idx = static_cast<size_t>((y * W + x) * 4);
            float fx = static_cast<float>(x) / W;
            float fy = static_cast<float>(y) / H;
            px[idx + 0] = static_cast<uint8_t>(24 + fx * 38);
            px[idx + 1] = static_cast<uint8_t>(26 + fy * 34);
            px[idx + 2] = static_cast<uint8_t>(38 + (1.0f - fx) * 46);
            px[idx + 3] = 255;
        }
    }
    m_defaultCoverTexture.createFromRGBA(px.data(), W, H);
}

void AppUI::loadCoverImage(const std::string& path) {
    if (path == m_loadedCoverPath) return;
    m_loadedCoverPath = path;
    if (path.empty() || !fs::exists(path)) {
        m_coverTexture.destroy();
        return;
    }
    int w = 0, h = 0, ch = 0;
    unsigned char* data = stbi_load(path.c_str(), &w, &h, &ch, 4);
    if (data && w > 0 && h > 0) {
        m_coverTexture.createFromRGBA(data, static_cast<uint32_t>(w), static_cast<uint32_t>(h));
    } else {
        m_coverTexture.destroy();
    }
    if (data) stbi_image_free(data);
}

void AppUI::onLocalFilePicked(const std::string& filePath, const std::string& displayName) {
    std::lock_guard<std::mutex> lock(m_pickMutex);
    m_pendingPickedFiles.emplace_back(filePath, displayName);
}

std::string AppUI::sleepTimerStatusText() const {
    AppSettings st = m_library.settings();
    if (!st.sleepTimer.enabled) return "Inactif";
    std::string out;
    if (st.sleepTimer.durationEnabled) {
        out += formatTime(std::max(0.0, m_sleepRemainingSec));
    }
    if (st.sleepTimer.clockEnabled) {
        char clk[16];
        std::snprintf(clk, sizeof(clk), "%02d:%02d", st.sleepTimer.clockHour, st.sleepTimer.clockMinute);
        if (!out.empty()) out += " | ";
        out += clk;
    }
    return out.empty() ? "Actif" : out;
}

void AppUI::updateSleepTimer(double dtSeconds) {
    AppSettings st = m_library.settings();
    auto& sleep = st.sleepTimer;

    if (!sleep.enabled) {
        m_sleepWasEnabled = false;
        m_player.setFadeMultiplier(1.0f);
        return;
    }

    if (!m_sleepWasEnabled || sleep.durationEnabled != m_sleepPrevDurEnabled || sleep.durationMinutes != m_sleepPrevDurMin) {
        if (sleep.durationEnabled) {
            m_sleepRemainingSec = static_cast<double>(std::max(1, sleep.durationMinutes)) * 60.0;
        }
        m_sleepWasEnabled = true;
        m_sleepPrevDurEnabled = sleep.durationEnabled;
        m_sleepPrevDurMin = sleep.durationMinutes;
    }

    bool shouldStop = false;
    float fadeMult = 1.0f;

    if (sleep.durationEnabled) {
        if (m_player.isPlaying()) {
            m_sleepRemainingSec -= dtSeconds;
        }
        if (sleep.fadeOutOnStop && m_sleepRemainingSec > 0.0 && m_sleepRemainingSec <= 3.0) {
            fadeMult = std::clamp(static_cast<float>(m_sleepRemainingSec / 3.0), 0.0f, 1.0f);
        }
        if (m_sleepRemainingSec <= 0.0) {
            m_sleepRemainingSec = 0.0;
            shouldStop = true;
        }
    }

    if (sleep.clockEnabled) {
        std::time_t now = std::time(nullptr);
        std::tm localTm{};
        localtime_r(&now, &localTm);
        int key = (localTm.tm_year * 100000000) + (localTm.tm_mon * 1000000) +
                  (localTm.tm_mday * 10000) + (localTm.tm_hour * 100) + localTm.tm_min;
        if (localTm.tm_hour == sleep.clockHour && localTm.tm_min == sleep.clockMinute && key != m_lastClockTriggerKey) {
            m_lastClockTriggerKey = key;
            shouldStop = true;
        }
    }

    m_player.setFadeMultiplier(fadeMult);

    if (shouldStop) {
        m_player.pause();
        m_player.setFadeMultiplier(1.0f);
        sleep.enabled = false;
        m_sleepWasEnabled = false;
        m_library.updateSettings(st);
        m_library.save();
        m_playbackNotice = "Pause automatique (Minuteur)";
        AppLog::instance().add("[SleepTimer] Playback paused by sleep timer");
    }
}

void AppUI::update(double dtSeconds) {
    {
        std::vector<std::pair<std::string, std::string>> picked;
        {
            std::lock_guard<std::mutex> lock(m_pickMutex);
            picked.swap(m_pendingPickedFiles);
        }
        for (const auto& [path, name] : picked) {
            std::string targetPl = m_selectedPlaylistId;
            if (targetPl.empty()) {
                auto sums = m_library.playlistSummaries();
                if (!sums.empty()) targetPl = sums.front().id;
            }
            if (!targetPl.empty()) {
                m_library.addLocalTrack(targetPl, path, "", name, "Local", false);
                m_library.save();
                m_playbackNotice = "Ajouté : " + name;
            }
        }
    }

    {
        std::string pendingUri;
        Track pendingTr;
        std::string pendingPl;
        bool hasPending = false;
        {
            std::lock_guard<std::mutex> lock(m_pendingMutex);
            if (m_hasPendingOpen) {
                hasPending = true;
                pendingUri = std::move(m_pendingOpenUri);
                pendingTr = std::move(m_pendingTrack);
                pendingPl = std::move(m_pendingPlaylistId);
                m_hasPendingOpen = false;
            }
        }
        if (hasPending) {
            applyAudioForTrack(pendingPl, pendingTr);
            if (m_player.open(pendingUri, true)) {
                m_currentPlaylistId = pendingPl;
                m_currentTrack = pendingTr;
                m_hasCurrentTrack = true;
                m_playbackNotice.clear();
                loadCoverImage(pendingTr.localThumbnailPath);
                m_lyrics.fetchForTrackAsync(pendingTr.id, pendingTr.title, pendingTr.artist,
                                            pendingTr.durationSec, m_library.offlineMode());
            } else {
                m_playbackNotice = m_player.lastError();
            }
        }
    }

    if (m_player.consumeEnded()) {
        if (m_repeatMode == 1 && m_hasCurrentTrack) {
            playTrack(m_currentPlaylistId, m_currentTrack);
        } else {
            playNext();
        }
    }

    updateSleepTimer(dtSeconds);
}

void AppUI::applyAudioForTrack(const std::string& playlistId, const Track& track) {
    AppSettings st = m_library.settings();
    std::array<float, 5> eq = st.eqGainsDb;
    float extraDb = 0.0f;

    if (auto pl = m_library.getPlaylist(playlistId); pl && pl->audioOverride.enabled) {
        extraDb += pl->audioOverride.gainDb;
        eq = pl->audioOverride.eqGainsDb;
    }
    if (track.audioOverride.enabled) {
        extraDb += track.audioOverride.gainDb;
        eq = track.audioOverride.eqGainsDb;
    }

    m_player.setExtraGainDb(extraDb);
    m_player.setEqGains(eq);
    m_player.setAudioMixer(st.preampDb, st.balance, st.stereoWidth, st.monoMix, st.softLimiter);
}

void AppUI::playTrack(const std::string& playlistId, const Track& track) {
    if (!track.localMediaPath.empty() && fs::exists(track.localMediaPath)) {
        applyAudioForTrack(playlistId, track);
        if (m_player.open(track.localMediaPath, true)) {
            m_currentPlaylistId = playlistId;
            m_currentTrack = track;
            m_hasCurrentTrack = true;
            m_playbackNotice.clear();
            loadCoverImage(track.localThumbnailPath);
            m_lyrics.fetchForTrackAsync(track.id, track.title, track.artist,
                                        track.durationSec, m_library.offlineMode());
        } else {
            m_playbackNotice = m_player.lastError();
        }
        return;
    }

    if (track.sourceUrl.empty()) {
        m_playbackNotice = "Aucun fichier audio associé";
        return;
    }

    if (m_library.offlineMode()) {
        m_playbackNotice = "Hors ligne : titre non téléchargé";
        return;
    }

    m_playbackNotice = "Chargement du flux...";
    m_sync.resolveDirectStreamAsync(track, [this, playlistId, track](bool ok, const std::string& url, const std::string& err) {
        std::lock_guard<std::mutex> lock(m_pendingMutex);
        if (ok && !url.empty()) {
            m_hasPendingOpen = true;
            m_pendingOpenUri = url;
            m_pendingTrack = track;
            m_pendingPlaylistId = playlistId;
        } else {
            m_playbackNotice = err.empty() ? "Flux indisponible" : err;
        }
    });
}

void AppUI::enqueueTrack(const std::string& playlistId, const Track& track) {
    m_queue.push_back({ playlistId, track });
    m_playbackNotice = "Ajouté à la file : " + track.title;
}

void AppUI::playNext() {
    if (!m_queue.empty()) {
        if (m_queueIndex + 1 < static_cast<int>(m_queue.size())) {
            ++m_queueIndex;
            m_playingFromQueue = true;
            playTrack(m_queue[m_queueIndex].playlistId, m_queue[m_queueIndex].track);
            return;
        } else if (m_repeatMode == 2) {
            m_queueIndex = 0;
            m_playingFromQueue = true;
            playTrack(m_queue[0].playlistId, m_queue[0].track);
            return;
        }
    }

    auto pl = m_library.getPlaylist(m_currentPlaylistId.empty() ? m_selectedPlaylistId : m_currentPlaylistId);
    if (!pl || pl->tracks.empty()) return;

    if (m_shuffle && pl->tracks.size() > 1) {
        static thread_local std::mt19937 rng{std::random_device{}()};
        std::uniform_int_distribution<size_t> dist(0, pl->tracks.size() - 1);
        size_t idx = dist(rng);
        playTrack(pl->id, pl->tracks[idx]);
        return;
    }

    for (size_t i = 0; i < pl->tracks.size(); ++i) {
        if (pl->tracks[i].id == m_currentTrack.id) {
            size_t nextIdx = i + 1;
            if (nextIdx >= pl->tracks.size()) {
                if (m_repeatMode == 2) nextIdx = 0;
                else return;
            }
            playTrack(pl->id, pl->tracks[nextIdx]);
            return;
        }
    }
    playTrack(pl->id, pl->tracks.front());
}

void AppUI::playPrev() {
    if (m_player.positionSeconds() > 3.0) {
        m_player.seek(0.0);
        return;
    }

    if (m_playingFromQueue && m_queueIndex > 0 && m_queueIndex - 1 < static_cast<int>(m_queue.size())) {
        --m_queueIndex;
        playTrack(m_queue[m_queueIndex].playlistId, m_queue[m_queueIndex].track);
        return;
    }

    auto pl = m_library.getPlaylist(m_currentPlaylistId.empty() ? m_selectedPlaylistId : m_currentPlaylistId);
    if (!pl || pl->tracks.empty()) return;

    for (size_t i = 0; i < pl->tracks.size(); ++i) {
        if (pl->tracks[i].id == m_currentTrack.id) {
            size_t prevIdx = (i == 0) ? (pl->tracks.size() - 1) : (i - 1);
            playTrack(pl->id, pl->tracks[prevIdx]);
            return;
        }
    }
}

void AppUI::render(float dpVal, float safeTopPx, float safeBottomPx) {
    m_dp = dpVal;
    if (std::abs(m_appliedStyleDp - m_dp) > 0.08f) {
        applyPaletteStyle(activePalette(), m_dp);
        m_appliedStyleDp = m_dp;
    }

    ImGuiIO& io = ImGui::GetIO();
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        m_wasDragging = false;
        m_holdTargetId.clear();
        m_holdAccumSec = 0.0;
    }

    float winW = io.DisplaySize.x;
    float winH = io.DisplaySize.y;
    if (winW <= 0.0f || winH <= 0.0f) return;

    float targetFocus = m_focusPlayerOpen ? 1.0f : 0.0f;
    float step = io.DeltaTime * 5.0f;
    if (m_focusAnim < targetFocus) m_focusAnim = std::min(1.0f, m_focusAnim + step);
    else if (m_focusAnim > targetFocus) m_focusAnim = std::max(0.0f, m_focusAnim - step);
    float easedFocus = easeOutCubic(m_focusAnim);

    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(winW, winH));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(dp(10.0f), dp(4.0f)));
    ImGui::Begin("##PhoneRoot", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                 ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                 ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoScrollbar);
    ImGui::PopStyleVar();

    if (safeTopPx > 0.0f) ImGui::Dummy(ImVec2(0.0f, safeTopPx));

    float availH = ImGui::GetContentRegionAvail().y - safeBottomPx;
    if (availH < dp(160.0f)) availH = dp(160.0f);

    if (m_focusAnim > 0.01f) {
        float offsetY = availH * (1.0f - easedFocus);
        if (offsetY > 0.5f) ImGui::SetCursorPosY(ImGui::GetCursorPosY() + offsetY);
        ImGui::BeginChild("##PhoneFocusStage", ImVec2(0.0f, std::max(1.0f, availH - offsetY)), false,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        renderPhoneFocusPlayer();
        ImGui::EndChild();
    } else {
        float topBarH = dp(48.0f);
        float miniPlayerH = dp(66.0f);
        float bottomNavH = dp(62.0f);
        float bodyH = std::max(dp(120.0f), availH - topBarH - miniPlayerH - bottomNavH - dp(16.0f));

        ImGui::BeginChild("##PhoneTopBar", ImVec2(0.0f, topBarH), false,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        renderTopBar();
        ImGui::EndChild();

        ImGui::BeginChild("##PhoneBody", ImVec2(0.0f, bodyH), true, ImGuiWindowFlags_NoScrollWithMouse);
        handleTouchScroll(false);
        switch (m_activeTab) {
            case MainTab::Playlists:  renderPlaylistsTab(); break;
            case MainTab::Import:     renderImportTab(); break;
            case MainTab::Queue:      renderQueueTab(); break;
            case MainTab::SleepTimer: renderSleepTimerTab(); break;
            case MainTab::Settings:   renderSettingsTab(); break;
        }
        ImGui::EndChild();

        ImGui::BeginChild("##PhoneMiniPlayer", ImVec2(0.0f, miniPlayerH), true,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        renderMiniPlayerBar();
        ImGui::EndChild();

        ImGui::BeginChild("##PhoneBottomNav", ImVec2(0.0f, bottomNavH), false,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        renderBottomNav();
        ImGui::EndChild();
    }

    renderCreatePlaylistModal();
    renderTrackMenuModal();
    renderPlaylistMenuModal();
    renderRenamePlaylistModal();
    ImGui::End();
}

void AppUI::renderTopBar() {
    TemplatePalette pal = activePalette();
    AppSettings st = m_library.settings();

    float rowH = ImGui::GetContentRegionAvail().y;
    float iconSz = dp(26.0f);
    ImGui::SetCursorPosY((rowH - iconSz) * 0.5f);
    m_icons.draw("app_logo", iconSz, pal.accent);
    ImGui::SameLine();
    ImGui::SetWindowFontScale(1.15f);
    ImGui::Text("StreamPulse");
    ImGui::SetWindowFontScale(1.0f);

    float availW = ImGui::GetContentRegionAvail().x;
    float rightBlockW = st.sleepTimer.enabled ? dp(148.0f) : dp(46.0f);
    ImGui::SameLine(std::max(dp(160.0f), ImGui::GetWindowContentRegionMax().x - rightBlockW));

    if (st.sleepTimer.enabled) {
        std::string txt = sleepTimerStatusText();
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(pal.accent.x, pal.accent.y, pal.accent.z, 0.25f));
        if (ImGui::Button((txt + "##top_sleep").c_str(), ImVec2(dp(96.0f), dp(34.0f)))) {
            m_activeTab = MainTab::SleepTimer;
        }
        ImGui::PopStyleColor();
        ImGui::SameLine();
    }

    bool offline = st.offlineMode;
    ImGui::PushStyleColor(ImGuiCol_Button, offline ? ImVec4(0.55f, 0.25f, 0.20f, 0.7f) : ImVec4(0.15f, 0.45f, 0.25f, 0.7f));
    if (m_icons.button("##top_net", offline ? "wifi_off" : "wifi", dp(22.0f), pal.textPrimary)) {
        m_library.setOfflineMode(!offline);
        m_library.save();
    }
    ImGui::PopStyleColor();
}

void AppUI::renderPlaylistsTab() {
    TemplatePalette pal = activePalette();
    auto playlists = m_library.playlistsCopy();

    // Horizontal playlist selector chips + "..." playlist menu button + "+" create button
    ImGui::BeginChild("##PlChips", ImVec2(0.0f, dp(48.0f)), false, ImGuiWindowFlags_HorizontalScrollbar);
    handleTouchScroll(true);

    auto chipBtn = [&](const char* label, bool active) -> bool {
        ImGui::PushStyleColor(ImGuiCol_Button, active ? pal.accent : pal.bgCard);
        bool clicked = ImGui::Button(label, ImVec2(0.0f, dp(38.0f)));
        ImGui::PopStyleColor();
        return clicked;
    };

    if (chipBtn("Favoris##chip", m_showLikedOnlyView) && !m_wasDragging) {
        m_showLikedOnlyView = true;
    }
    ImGui::SameLine();

    for (const auto& pl : playlists) {
        bool sel = !m_showLikedOnlyView && (m_selectedPlaylistId == pl.id);
        if (chipBtn((pl.name + "##chip_" + pl.id).c_str(), sel) && !m_wasDragging) {
            m_showLikedOnlyView = false;
            m_selectedPlaylistId = pl.id;
        }
        // Long-press on playlist chip opens Playlist Menu
        if (ImGui::IsItemActive() && !m_wasDragging) {
            std::string key = "pl_" + pl.id;
            if (m_holdTargetId != key) { m_holdTargetId = key; m_holdAccumSec = 0.0; }
            m_holdAccumSec += ImGui::GetIO().DeltaTime;
            if (m_holdAccumSec >= 0.45) {
                m_menuPlId = pl.id;
                m_openPlaylistMenu = true;
                m_holdTargetId.clear();
            }
        }
        ImGui::SameLine();
    }

    if (!m_showLikedOnlyView && !m_selectedPlaylistId.empty()) {
        if (ImGui::Button("...##pl_menu_btn", ImVec2(dp(42.0f), dp(38.0f))) && !m_wasDragging) {
            m_menuPlId = m_selectedPlaylistId;
            m_openPlaylistMenu = true;
        }
        ImGui::SameLine();
    }

    if (ImGui::Button("+##new_pl_chip", ImVec2(dp(42.0f), dp(38.0f))) && !m_wasDragging) {
        m_newPlNameBuf[0] = '\0';
        m_openCreatePlModal = true;
    }
    ImGui::EndChild();

    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##FilterTracks", "Filtrer les titres...", m_searchFilterBuf, sizeof(m_searchFilterBuf));
    std::string filterLower(m_searchFilterBuf);
    std::transform(filterLower.begin(), filterLower.end(), filterLower.begin(), ::tolower);

    if (!m_playbackNotice.empty()) {
        ImGui::TextColored(pal.accentSecondary, "%s", m_playbackNotice.c_str());
    }

    ImGui::Separator();

    struct DisplayItem { std::string plId; Track track; };
    std::vector<DisplayItem> items;
    if (m_showLikedOnlyView) {
        for (const auto& pl : playlists) {
            for (const auto& t : pl.tracks) {
                if (t.liked) items.push_back({ pl.id, t });
            }
        }
    } else {
        for (const auto& pl : playlists) {
            if (pl.id == m_selectedPlaylistId) {
                for (const auto& t : pl.tracks) items.push_back({ pl.id, t });
                break;
            }
        }
    }

    if (items.empty()) {
        ImGui::Dummy(ImVec2(0.0f, dp(24.0f)));
        ImGui::TextDisabled("Aucun titre ici.");
        ImGui::TextDisabled("Allez dans 'Importer' pour ajouter des fichiers audio.");
        return;
    }

    for (size_t i = 0; i < items.size(); ++i) {
        const auto& item = items[i];
        const Track& t = item.track;
        if (!filterLower.empty()) {
            std::string hay = t.title + " " + t.artist;
            std::transform(hay.begin(), hay.end(), hay.begin(), ::tolower);
            if (hay.find(filterLower) == std::string::npos) continue;
        }

        bool isPlayingThis = m_hasCurrentTrack && m_currentTrack.id == t.id;
        ImGui::PushID(static_cast<int>(i));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, isPlayingThis
            ? ImVec4(pal.accent.x, pal.accent.y, pal.accent.z, 0.18f)
            : pal.bgCard);

        ImGui::BeginChild("##TrackRow", ImVec2(0.0f, dp(70.0f)), true, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        float rowW = ImGui::GetContentRegionAvail().x;
        float rowH = ImGui::GetContentRegionAvail().y;

        ImGui::SetCursorPosY((rowH - dp(26.0f)) * 0.5f);
        m_icons.draw(platformIconKey(t.platform), dp(26.0f), isPlayingThis ? pal.accent : pal.textMuted);
        ImGui::SameLine();

        ImGui::BeginGroup();
        ImGui::Text("%s", normalizeUtf8Display(t.title).c_str());
        ImGui::TextDisabled("%s", normalizeUtf8Display(t.artist).c_str());
        ImGui::EndGroup();

        // Tap to play, Hold (0.45s) to open Track Menu
        if (ImGui::IsItemHovered() && ImGui::IsMouseReleased(ImGuiMouseButton_Left) && !m_wasDragging && m_holdAccumSec < 0.45) {
            playTrack(item.plId, t);
        }
        if (ImGui::IsItemActive() && !m_wasDragging) {
            std::string key = "tr_" + t.id;
            if (m_holdTargetId != key) { m_holdTargetId = key; m_holdAccumSec = 0.0; }
            m_holdAccumSec += ImGui::GetIO().DeltaTime;
            if (m_holdAccumSec >= 0.45) {
                m_menuTrackPlId = item.plId;
                m_menuTrack = t;
                m_openTrackMenu = true;
                m_holdTargetId.clear();
            }
        }

        ImGui::SameLine(std::max(dp(150.0f), rowW - dp(122.0f)));
        ImGui::SetCursorPosY((rowH - dp(34.0f)) * 0.5f);
        if (m_icons.button("##like", t.liked ? "heart_filled" : "heart", dp(24.0f),
                           t.liked ? pal.accent : pal.textMuted) && !m_wasDragging) {
            m_library.toggleTrackLike(item.plId, t.id);
            m_library.save();
        }
        ImGui::SameLine();
        if (m_icons.button("##play", "play", dp(24.0f), pal.accent) && !m_wasDragging) {
            playTrack(item.plId, t);
        }
        ImGui::SameLine();
        if (ImGui::Button("...##more", ImVec2(dp(38.0f), dp(34.0f))) && !m_wasDragging) {
            m_menuTrackPlId = item.plId;
            m_menuTrack = t;
            m_openTrackMenu = true;
        }

        ImGui::EndChild();
        ImGui::PopStyleColor();
        ImGui::PopID();
    }
}

void AppUI::renderImportTab() {
    TemplatePalette pal = activePalette();
    ImGui::SetWindowFontScale(1.1f);
    ImGui::Text("Recherche & Import");
    ImGui::SetWindowFontScale(1.0f);
    if (!m_playbackNotice.empty()) {
        ImGui::TextColored(pal.accentSecondary, "%s", m_playbackNotice.c_str());
    }
    ImGui::Separator();

    // 1. Direct Search (YouTube Music / YouTube / TikTok)
    ImGui::Text("Recherche directe");
    const char* platLabels[] = { "YT Music", "YouTube", "TikTok" };
    for (int i = 0; i < 3; ++i) {
        if (i > 0) ImGui::SameLine();
        bool active = (m_searchPlatformIdx == i);
        ImGui::PushStyleColor(ImGuiCol_Button, active ? pal.accent : pal.bgCard);
        if (ImGui::Button((std::string(platLabels[i]) + "##sp_" + std::to_string(i)).c_str(), ImVec2(dp(96.0f), dp(36.0f))) && !m_wasDragging) {
            m_searchPlatformIdx = i;
        }
        ImGui::PopStyleColor();
    }

    ImGui::SetNextItemWidth(-1.0f);
    bool enterSearch = ImGui::InputTextWithHint("##DirectSearch", "Titre, artiste ou lien...",
                                               m_directSearchBuf, sizeof(m_directSearchBuf),
                                               ImGuiInputTextFlags_EnterReturnsTrue);

    ImGui::PushStyleColor(ImGuiCol_Button, pal.accent);
    bool clickSearch = ImGui::Button(m_searching ? "Recherche en cours..." : "Rechercher", ImVec2(-1.0f, dp(44.0f)));
    ImGui::PopStyleColor();

    if ((enterSearch || (clickSearch && !m_wasDragging)) && !m_searching && m_directSearchBuf[0] != '\0') {
        Platform plat = (m_searchPlatformIdx == 0) ? Platform::YouTubeMusic
                      : (m_searchPlatformIdx == 1 ? Platform::YouTube : Platform::TikTok);
        m_searching = true;
        {
            std::lock_guard<std::mutex> lock(m_searchMutex);
            m_searchError.clear();
            m_searchResults.clear();
        }
        m_sync.searchPlatformAsync(plat, m_directSearchBuf, 15, [this](bool ok, const std::vector<Track>& res, const std::string& err) {
            std::lock_guard<std::mutex> lock(m_searchMutex);
            m_searchResults = res;
            m_searchError = ok ? "" : err;
            m_searching = false;
        });
    }

    {
        std::lock_guard<std::mutex> lock(m_searchMutex);
        if (!m_searchError.empty()) {
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.45f, 1.0f), "%s", m_searchError.c_str());
        }
        for (size_t i = 0; i < m_searchResults.size(); ++i) {
            const Track& r = m_searchResults[i];
            ImGui::PushID(static_cast<int>(i) + 5000);
            ImGui::PushStyleColor(ImGuiCol_ChildBg, pal.bgCard);
            ImGui::BeginChild("##SearchResRow", ImVec2(0.0f, dp(64.0f)), true, ImGuiWindowFlags_NoScrollbar);
            float rowW = ImGui::GetContentRegionAvail().x;
            float rowH = ImGui::GetContentRegionAvail().y;

            ImGui::BeginGroup();
            ImGui::Text("%s", normalizeUtf8Display(r.title).c_str());
            ImGui::TextDisabled("%s", normalizeUtf8Display(r.artist).c_str());
            ImGui::EndGroup();

            ImGui::SameLine(std::max(dp(150.0f), rowW - dp(112.0f)));
            ImGui::SetCursorPosY((rowH - dp(34.0f)) * 0.5f);
            if (m_icons.button("##sr_play", "play", dp(24.0f), pal.accent) && !m_wasDragging) {
                playTrack(m_selectedPlaylistId, r);
            }
            ImGui::SameLine();
            if (m_icons.button("##sr_add", "add", dp(24.0f), pal.textPrimary) && !m_wasDragging) {
                std::string targetPl = m_selectedPlaylistId;
                if (targetPl.empty()) {
                    auto sums = m_library.playlistSummaries();
                    if (!sums.empty()) targetPl = sums.front().id;
                }
                if (!targetPl.empty()) {
                    m_library.addTrackToPlaylist(targetPl, r);
                    m_library.save();
                    m_playbackNotice = "Ajouté : " + r.title;
                }
            }
            ImGui::SameLine();
            if (m_icons.button("##sr_dl", "download", dp(24.0f), pal.accentSecondary) && !m_wasDragging) {
                std::string targetPl = m_selectedPlaylistId;
                if (targetPl.empty()) {
                    auto sums = m_library.playlistSummaries();
                    if (!sums.empty()) targetPl = sums.front().id;
                }
                if (!targetPl.empty()) {
                    m_library.addTrackToPlaylist(targetPl, r);
                    m_sync.queueDirectDownload(r, targetPl, false);
                    m_library.save();
                    m_playbackNotice = "Téléchargement lancé : " + r.title;
                }
            }
            ImGui::EndChild();
            ImGui::PopStyleColor();
            ImGui::PopID();
        }
    }

    ImGui::Dummy(ImVec2(0.0f, dp(10.0f)));
    ImGui::Separator();

    // 2. Import Playlist by URL
    ImGui::Text("Importer une Playlist (URL)");
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##ImportPlUrl", "https://youtube.com/playlist?list=...", m_importPlUrlBuf, sizeof(m_importPlUrlBuf));
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##ImportPlName", "Nom (optionnel)", m_importPlNameBuf, sizeof(m_importPlNameBuf));
    ImGui::Checkbox("Auto-Sync", &m_importAutoSync);
    ImGui::SameLine();
    ImGui::Checkbox("Auto-Download", &m_importAutoDownload);

    if (ImGui::Button("Importer la playlist", ImVec2(-1.0f, dp(46.0f))) && !m_wasDragging) {
        if (m_importPlUrlBuf[0] != '\0') {
            std::string url(m_importPlUrlBuf);
            Platform plat = LibraryManager::detectPlatform(url);
            std::string name = (m_importPlNameBuf[0] != '\0') ? std::string(m_importPlNameBuf) : "Nouvelle Playlist";
            std::string newId = m_library.createPlaylist(name, plat, url, m_importAutoSync, m_importAutoDownload, false);
            m_selectedPlaylistId = newId;
            m_library.save();
            m_sync.syncPlaylistAsync(newId);
            m_playbackNotice = "Synchronisation de la playlist lancée...";
            m_importPlUrlBuf[0] = '\0';
            m_importPlNameBuf[0] = '\0';
        }
    }

    ImGui::Dummy(ImVec2(0.0f, dp(10.0f)));
    ImGui::Separator();

    // 3. Local File Import
    ImGui::Text("Fichiers locaux");
    if (ImGui::Button("Choisir un fichier audio (Téléphone)", ImVec2(-1.0f, dp(48.0f))) && !m_wasDragging) {
        if (m_bridge.requestPickAudioFile) m_bridge.requestPickAudioFile();
    }
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##ManPath", "/sdcard/Music/song.mp3", m_manualPathBuf, sizeof(m_manualPathBuf));
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##ManTitle", "Titre (optionnel)", m_manualTitleBuf, sizeof(m_manualTitleBuf));
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##ManArtist", "Artiste (optionnel)", m_manualArtistBuf, sizeof(m_manualArtistBuf));

    if (ImGui::Button("Ajouter le fichier local", ImVec2(-1.0f, dp(44.0f))) && !m_wasDragging) {
        if (m_manualPathBuf[0] != '\0') {
            std::string targetPl = m_selectedPlaylistId;
            if (targetPl.empty()) {
                auto sums = m_library.playlistSummaries();
                if (!sums.empty()) targetPl = sums.front().id;
            }
            if (!targetPl.empty()) {
                m_library.addLocalTrack(targetPl, m_manualPathBuf, "", m_manualTitleBuf, m_manualArtistBuf, false);
                m_library.save();
                m_playbackNotice = "Titre ajouté !";
                m_manualPathBuf[0] = '\0';
                m_manualTitleBuf[0] = '\0';
                m_manualArtistBuf[0] = '\0';
            }
        }
    }

    ImGui::Dummy(ImVec2(0.0f, dp(10.0f)));
    if (ImGui::Button("+ Créer une nouvelle playlist vide", ImVec2(-1.0f, dp(44.0f))) && !m_wasDragging) {
        m_newPlNameBuf[0] = '\0';
        m_openCreatePlModal = true;
    }
}

void AppUI::renderQueueTab() {
    TemplatePalette pal = activePalette();
    ImGui::SetWindowFontScale(1.1f);
    ImGui::Text("File d'attente (%zu)", m_queue.size());
    ImGui::SetWindowFontScale(1.0f);
    ImGui::SameLine();
    if (ImGui::Button("Vider", ImVec2(dp(76.0f), dp(34.0f)))) {
        m_queue.clear();
        m_queueIndex = -1;
    }
    ImGui::Separator();

    if (m_queue.empty()) {
        ImGui::TextDisabled("La file d'attente est vide.");
        return;
    }

    for (size_t i = 0; i < m_queue.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        bool current = (static_cast<int>(i) == m_queueIndex);
        if (current) ImGui::PushStyleColor(ImGuiCol_Text, pal.accent);
        if (ImGui::Selectable((m_queue[i].track.title + " - " + m_queue[i].track.artist).c_str(),
                              current, 0, ImVec2(0.0f, dp(44.0f))) && !m_wasDragging) {
            m_queueIndex = static_cast<int>(i);
            m_playingFromQueue = true;
            playTrack(m_queue[i].playlistId, m_queue[i].track);
        }
        if (current) ImGui::PopStyleColor();
        ImGui::PopID();
    }
}

void AppUI::renderSleepTimerTab() {
    TemplatePalette pal = activePalette();
    AppSettings st = m_library.settings();
    auto& sleep = st.sleepTimer;
    bool changed = false;

    m_icons.draw("history", dp(24.0f), pal.accent);
    ImGui::SameLine();
    ImGui::SetWindowFontScale(1.12f);
    ImGui::Text("Pause Automatique (Sleep Timer)");
    ImGui::SetWindowFontScale(1.0f);
    ImGui::Separator();

    if (ImGui::Checkbox("Activer le Sleep Timer", &sleep.enabled)) {
        changed = true;
        if (sleep.enabled && sleep.durationEnabled) {
            m_sleepRemainingSec = static_cast<double>(std::max(1, sleep.durationMinutes)) * 60.0;
        }
    }

    if (sleep.enabled) {
        ImGui::TextColored(pal.accent, "Statut : %s", sleepTimerStatusText().c_str());
    } else {
        ImGui::TextDisabled("Statut : Inactif");
    }

    ImGui::Dummy(ImVec2(0.0f, dp(6.0f)));

    // Option 1: Countdown duration
    ImGui::PushStyleColor(ImGuiCol_ChildBg, pal.bgCard);
    ImGui::BeginChild("##SleepDurCard", ImVec2(0.0f, dp(165.0f)), true, ImGuiWindowFlags_NoScrollbar);
    if (ImGui::Checkbox("Option 1 : Arrêter après une durée", &sleep.durationEnabled)) {
        changed = true;
        if (sleep.durationEnabled) {
            m_sleepRemainingSec = static_cast<double>(std::max(1, sleep.durationMinutes)) * 60.0;
        }
    }
    if (sleep.durationEnabled) {
        ImGui::Text("Durée : %d min", sleep.durationMinutes);
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::SliderInt("##SleepMinSlider", &sleep.durationMinutes, 1, 240, "%d min")) {
            changed = true;
            m_sleepRemainingSec = static_cast<double>(sleep.durationMinutes) * 60.0;
        }
        const int presets[] = { 15, 30, 45, 60, 120 };
        for (int p : presets) {
            char lbl[16];
            std::snprintf(lbl, sizeof(lbl), "%dm##sp_%d", p, p);
            if (ImGui::Button(lbl, ImVec2(dp(56.0f), dp(36.0f)))) {
                sleep.durationMinutes = p;
                m_sleepRemainingSec = static_cast<double>(p) * 60.0;
                changed = true;
            }
            ImGui::SameLine();
        }
        ImGui::NewLine();
    } else {
        ImGui::TextDisabled("Désactivée (optionnelle)");
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();

    ImGui::Dummy(ImVec2(0.0f, dp(6.0f)));

    // Option 2: Exact clock time
    ImGui::PushStyleColor(ImGuiCol_ChildBg, pal.bgCard);
    ImGui::BeginChild("##SleepClockCard", ImVec2(0.0f, dp(145.0f)), true, ImGuiWindowFlags_NoScrollbar);
    if (ImGui::Checkbox("Option 2 : Arrêter à une heure précise", &sleep.clockEnabled)) {
        changed = true;
    }
    if (sleep.clockEnabled) {
        ImGui::SetWindowFontScale(1.25f);
        ImGui::Text("Heure cible : %02d:%02d", sleep.clockHour, sleep.clockMinute);
        ImGui::SetWindowFontScale(1.0f);

        if (ImGui::Button("-1h", ImVec2(dp(56.0f), dp(38.0f)))) { sleep.clockHour = (sleep.clockHour + 23) % 24; changed = true; }
        ImGui::SameLine();
        if (ImGui::Button("+1h", ImVec2(dp(56.0f), dp(38.0f)))) { sleep.clockHour = (sleep.clockHour + 1) % 24; changed = true; }
        ImGui::SameLine();
        if (ImGui::Button("-5m", ImVec2(dp(56.0f), dp(38.0f)))) { sleep.clockMinute = (sleep.clockMinute + 55) % 60; changed = true; }
        ImGui::SameLine();
        if (ImGui::Button("+5m", ImVec2(dp(56.0f), dp(38.0f)))) { sleep.clockMinute = (sleep.clockMinute + 5) % 60; changed = true; }
        ImGui::SameLine();
        if (ImGui::Button("+1m", ImVec2(dp(56.0f), dp(38.0f)))) { sleep.clockMinute = (sleep.clockMinute + 1) % 60; changed = true; }
    } else {
        ImGui::TextDisabled("Désactivée (optionnelle)");
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();

    ImGui::Dummy(ImVec2(0.0f, dp(6.0f)));
    if (ImGui::Checkbox("Fondu audio (3s) avant la pause", &sleep.fadeOutOnStop)) {
        changed = true;
    }

    if (changed) {
        m_library.updateSettings(st);
        m_library.save();
    }
}

void AppUI::renderSettingsTab() {
    AppSettings st = m_library.settings();
    bool changed = false;

    ImGui::SetWindowFontScale(1.1f);
    ImGui::Text("Paramètres");
    ImGui::SetWindowFontScale(1.0f);
    ImGui::Separator();

    const char* tplNames[] = {
        "YouTube Music", "Spotify", "TikTok", "Minimal",
        "Neon Night", "Cyber Mint", "Sunset Synth", "Emerald Dark"
    };
    int curTpl = static_cast<int>(st.activeTemplate);
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::Combo("##ThemeCombo", &curTpl, tplNames, 8)) {
        st.activeTemplate = static_cast<GuiTemplate>(curTpl);
        st.activeCustomThemeIndex = -1;
        changed = true;
    }

    if (ImGui::Checkbox("Mode Hors Ligne", &st.offlineMode)) changed = true;

    ImGui::Separator();
    ImGui::Text("Égaliseur 5 Bandes & Audio");
    const char* bandLabels[5] = { "60 Hz", "230 Hz", "910 Hz", "3.6 kHz", "14 kHz" };
    for (int i = 0; i < 5; ++i) {
        if (ImGui::SliderFloat(bandLabels[i], &st.eqGainsDb[i], -12.0f, 12.0f, "%.1f dB")) {
            m_player.setEqGains(st.eqGainsDb);
            changed = true;
        }
    }
    if (ImGui::SliderFloat("Préampli", &st.preampDb, -12.0f, 12.0f, "%.1f dB")) changed = true;
    if (ImGui::SliderFloat("Balance G/D", &st.balance, -1.0f, 1.0f, "%.2f")) changed = true;
    if (ImGui::SliderFloat("Largeur Stéréo", &st.stereoWidth, 0.0f, 2.0f, "%.2f")) changed = true;
    if (ImGui::Checkbox("Mode Mono", &st.monoMix)) changed = true;
    if (ImGui::Checkbox("Limiteur Doux", &st.softLimiter)) changed = true;

    if (changed) {
        m_library.updateSettings(st);
        m_library.save();
        applyPaletteStyle(activePalette(), m_dp);
        m_player.setAudioMixer(st.preampDb, st.balance, st.stereoWidth, st.monoMix, st.softLimiter);
    }
}

void AppUI::renderMiniPlayerBar() {
    TemplatePalette pal = activePalette();
    float availW = ImGui::GetContentRegionAvail().x;
    float availH = ImGui::GetContentRegionAvail().y;

    float artSz = dp(46.0f);
    ImGui::SetCursorPosY((availH - artSz) * 0.5f);
    ImTextureID art = m_coverTexture.isValid() ? m_coverTexture.imguiId() : m_defaultCoverTexture.imguiId();
    if (art) {
        ImGui::Image(art, ImVec2(artSz, artSz));
        if (ImGui::IsItemClicked()) m_focusPlayerOpen = true;
        ImGui::SameLine();
    }

    ImGui::BeginGroup();
    ImGui::Text("%s", m_hasCurrentTrack ? normalizeUtf8Display(m_currentTrack.title).c_str() : "Aucune lecture");
    ImGui::TextDisabled("%s", m_hasCurrentTrack ? normalizeUtf8Display(m_currentTrack.artist).c_str() : "Appuyez pour ouvrir");
    ImGui::EndGroup();
    if (ImGui::IsItemClicked()) m_focusPlayerOpen = true;

    ImGui::SameLine(std::max(dp(180.0f), availW - dp(86.0f)));
    ImGui::SetCursorPosY((availH - dp(36.0f)) * 0.5f);
    if (m_icons.button("##mini_pp", m_player.isPlaying() ? "pause" : "play", dp(28.0f), pal.accent)) {
        m_player.togglePlayPause();
    }
    ImGui::SameLine();
    ImGui::SetCursorPosY((availH - dp(32.0f)) * 0.5f);
    if (m_icons.button("##mini_next", "next", dp(24.0f), pal.textPrimary)) {
        playNext();
    }
}

void AppUI::renderBottomNav() {
    TemplatePalette pal = activePalette();
    float availW = ImGui::GetContentRegionAvail().x;
    float colW = availW / 5.0f;

    struct NavItem { MainTab tab; const char* icon; const char* label; };
    const NavItem items[] = {
        { MainTab::Playlists,  "music",    "Musique" },
        { MainTab::Import,     "add",      "Importer" },
        { MainTab::Queue,      "queue",    "File" },
        { MainTab::SleepTimer, "history",  "Minuteur" },
        { MainTab::Settings,   "settings", "Réglages" }
    };

    float iconSz = dp(22.0f);
    float btnSz = iconSz + dp(8.0f);
    float startY = ImGui::GetCursorPosY();

    for (int i = 0; i < 5; ++i) {
        bool active = (m_activeTab == items[i].tab);
        ImVec4 col = active ? pal.accent : pal.textMuted;
        float colX = colW * static_cast<float>(i);

        ImGui::SetCursorPos(ImVec2(colX + (colW - btnSz) * 0.5f, startY));
        if (m_icons.button(("##nav_" + std::to_string(i)).c_str(), items[i].icon, iconSz, col)) {
            m_activeTab = items[i].tab;
        }

        ImGui::SetWindowFontScale(0.82f);
        float txtW = ImGui::CalcTextSize(items[i].label).x;
        ImGui::SetCursorPos(ImVec2(colX + (colW - txtW) * 0.5f, startY + btnSz + dp(2.0f)));
        ImGui::TextColored(col, "%s", items[i].label);
        ImGui::SetWindowFontScale(1.0f);
    }
}

void AppUI::renderPhoneFocusPlayer() {
    TemplatePalette pal = activePalette();
    float availW = ImGui::GetContentRegionAvail().x;
    float totalH = ImGui::GetContentRegionAvail().y;

    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(1, 1, 1, 0.12f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(1, 1, 1, 0.22f));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, dp(18.0f));

    if (ImGui::Button("v##mob_close", ImVec2(dp(44.0f), dp(38.0f)))) {
        m_focusPlayerOpen = false;
    }
    ImGui::SameLine(std::max(dp(100.0f), availW - dp(48.0f)));
    if (m_icons.button("##mob_qbtn", "queue", dp(24.0f), m_mobileFocusQueue ? pal.accent : pal.textPrimary)) {
        m_mobileFocusQueue = !m_mobileFocusQueue;
    }

    float tgtMQ = m_mobileFocusQueue ? 1.0f : 0.0f;
    float mqStep = ImGui::GetIO().DeltaTime * 5.0f;
    if (m_mobQueueAnim < tgtMQ) m_mobQueueAnim = std::min(1.0f, m_mobQueueAnim + mqStep);
    else if (m_mobQueueAnim > tgtMQ) m_mobQueueAnim = std::max(0.0f, m_mobQueueAnim - mqStep);
    float easedMQ = easeOutCubic(m_mobQueueAnim);

    float bottomY = std::max(dp(220.0f), totalH - dp(215.0f));
    float topAreaH = dp(46.0f);
    float mediaMaxH = std::max(dp(140.0f), bottomY - topAreaH - dp(12.0f));
    float mediaMaxW = std::max(dp(140.0f), availW - dp(28.0f));

    ImTextureID texId = m_coverTexture.isValid() ? m_coverTexture.imguiId() : m_defaultCoverTexture.imguiId();
    float drawSz = std::min(mediaMaxW, mediaMaxH);
    ImGui::SetCursorPosX((availW - drawSz) * 0.5f);
    ImGui::SetCursorPosY(topAreaH + (mediaMaxH - drawSz) * 0.5f);
    if (texId) ImGui::Image(texId, ImVec2(drawSz, drawSz));

    float padX = dp(14.0f);
    float innerW = std::max(dp(120.0f), availW - padX * 2.0f);

    ImGui::SetCursorPos(ImVec2(padX, bottomY));
    ImGui::SetWindowFontScale(1.22f);
    ImGui::Text("%s", m_hasCurrentTrack ? normalizeUtf8Display(m_currentTrack.title).c_str() : "Aucune lecture");
    ImGui::SetWindowFontScale(1.0f);
    ImGui::SetCursorPosX(padX);
    ImGui::TextDisabled("%s", m_hasCurrentTrack ? normalizeUtf8Display(m_currentTrack.artist).c_str() : "");

    double pos = m_player.positionSeconds();
    double dur = m_player.durationSeconds();
    float frac = (dur > 0.1) ? std::clamp(static_cast<float>(pos / dur), 0.0f, 1.0f) : 0.0f;
    ImGui::SetCursorPos(ImVec2(padX, bottomY + dp(60.0f)));
    ImVec2 seekMin = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##MobSeek", ImVec2(innerW, dp(28.0f)));
    bool sAct = ImGui::IsItemActive();
    if ((sAct || ImGui::IsItemClicked()) && dur > 0.1) {
        float nf = std::clamp((ImGui::GetIO().MousePos.x - seekMin.x) / std::max(1.0f, innerW), 0.0f, 1.0f);
        m_player.seek(static_cast<double>(nf) * dur);
        frac = nf;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float sy = seekMin.y + dp(14.0f);
    dl->AddRectFilled(ImVec2(seekMin.x, sy - dp(2.0f)), ImVec2(seekMin.x + innerW, sy + dp(2.0f)), ImGui::GetColorU32(ImVec4(1, 1, 1, 0.22f)));
    dl->AddRectFilled(ImVec2(seekMin.x, sy - dp(2.0f)), ImVec2(seekMin.x + innerW * frac, sy + dp(2.0f)), ImGui::GetColorU32(pal.accent));
    dl->AddCircleFilled(ImVec2(seekMin.x + innerW * frac, sy), sAct ? dp(9.0f) : dp(7.0f), ImGui::GetColorU32(pal.accent));

    ImGui::SetCursorPos(ImVec2(padX, bottomY + dp(90.0f)));
    ImGui::TextDisabled("%s", formatTime(pos).c_str());
    std::string durStr = dur > 0.1 ? formatTime(dur) : "--:--";
    float durW = ImGui::CalcTextSize(durStr.c_str()).x;
    ImGui::SetCursorPos(ImVec2(padX + innerW - durW, bottomY + dp(90.0f)));
    ImGui::TextDisabled("%s", durStr.c_str());

    float ctrlCenterY = bottomY + dp(152.0f);
    float g = std::max(dp(8.0f), (availW - dp(210.0f)) / 6.0f);
    float shufCX = g + dp(16.0f);
    float prevCX = g + dp(32.0f) + g + dp(20.0f);
    float playCX = g + dp(32.0f) + g + dp(40.0f) + g + dp(34.0f);
    float nextCX = playCX + dp(34.0f) + g + dp(20.0f);
    float repCX  = availW - g - dp(16.0f);

    auto mobIconBtn = [&](const char* id, float cxBtn, const char* icon, float iconSz, ImVec4 tint) -> bool {
        float btnSz = iconSz + dp(14.0f);
        ImGui::SetCursorPos(ImVec2(cxBtn - btnSz * 0.5f, ctrlCenterY - btnSz * 0.5f));
        return m_icons.button(id, icon, iconSz, tint);
    };

    if (mobIconBtn("##mob_shuf", shufCX, "shuffle", dp(24.0f), m_shuffle ? pal.accent : pal.textMuted)) {
        m_shuffle = !m_shuffle;
        AppSettings st = m_library.settings();
        st.shuffle = m_shuffle;
        m_library.updateSettings(st);
        m_library.save();
    }
    if (mobIconBtn("##mob_prev", prevCX, "prev", dp(30.0f), pal.textPrimary)) playPrev();

    float playBtnSz = dp(66.0f);
    ImGui::SetCursorPos(ImVec2(playCX - playBtnSz * 0.5f, ctrlCenterY - playBtnSz * 0.5f));
    ImGui::PushStyleColor(ImGuiCol_Button, pal.accent);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, pal.accentHover);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, dp(33.0f));
    if (m_icons.button("##mob_pp", m_player.isPlaying() ? "pause" : "play", dp(34.0f), ImVec4(1, 1, 1, 1))) {
        m_player.togglePlayPause();
    }
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);

    if (mobIconBtn("##mob_next", nextCX, "next", dp(30.0f), pal.textPrimary)) playNext();

    const char* repIcon = (m_repeatMode == 1) ? "repeat_one" : (m_repeatMode == 2 ? "repeat_all" : "repeat");
    if (mobIconBtn("##mob_rep", repCX, repIcon, dp(24.0f), m_repeatMode > 0 ? pal.accent : pal.textMuted)) {
        m_repeatMode = (m_repeatMode + 1) % 3;
        AppSettings st = m_library.settings();
        st.repeatMode = m_repeatMode;
        m_library.updateSettings(st);
        m_library.save();
    }

    ImGui::PopStyleVar();
    ImGui::PopStyleColor(3);

    if (m_mobQueueAnim > 0.01f) {
        float qH = (totalH - dp(60.0f)) * easedMQ;
        ImGui::SetCursorPos(ImVec2(dp(8.0f), totalH - qH));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(pal.bgSidebar.x, pal.bgSidebar.y, pal.bgSidebar.z, 0.96f));
        ImGui::BeginChild("##MobFocusQueue", ImVec2(availW - dp(16.0f), qH), true, ImGuiWindowFlags_NoScrollWithMouse);
        handleTouchScroll(false);
        renderQueueTab();
        ImGui::EndChild();
        ImGui::PopStyleColor();
    }
}

void AppUI::renderCreatePlaylistModal() {
    if (m_openCreatePlModal) {
        ImGui::OpenPopup("###CreatePlModal");
        m_openCreatePlModal = false;
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("###CreatePlModal", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) {
        ImGui::Text("Nouvelle Playlist");
        ImGui::SetNextItemWidth(dp(260.0f));
        ImGui::InputTextWithHint("##PlName", "Nom de la playlist", m_newPlNameBuf, sizeof(m_newPlNameBuf));
        if (ImGui::Button("Créer", ImVec2(dp(124.0f), dp(42.0f)))) {
            if (m_newPlNameBuf[0] != '\0') {
                m_selectedPlaylistId = m_library.createPlaylist(m_newPlNameBuf, Platform::Local);
                m_library.save();
            }
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Annuler", ImVec2(dp(124.0f), dp(42.0f)))) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

void AppUI::renderTrackMenuModal() {
    if (m_openTrackMenu) {
        ImGui::OpenPopup("###TrackMenuModal");
        m_openTrackMenu = false;
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("###TrackMenuModal", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) {
        ImGui::Text("%s", normalizeUtf8Display(m_menuTrack.title).c_str());
        ImGui::Separator();

        float w = dp(260.0f);
        float h = dp(44.0f);
        if (ImGui::Button("Lire maintenant", ImVec2(w, h))) {
            playTrack(m_menuTrackPlId, m_menuTrack);
            ImGui::CloseCurrentPopup();
        }
        if (ImGui::Button("Ajouter à la file", ImVec2(w, h))) {
            enqueueTrack(m_menuTrackPlId, m_menuTrack);
            ImGui::CloseCurrentPopup();
        }
        if (ImGui::Button(m_menuTrack.liked ? "Retirer des favoris" : "Ajouter aux favoris", ImVec2(w, h))) {
            m_library.toggleTrackLike(m_menuTrackPlId, m_menuTrack.id);
            m_library.save();
            ImGui::CloseCurrentPopup();
        }
        if (ImGui::Button("Supprimer de la playlist", ImVec2(w, h))) {
            m_library.removeTrackFromPlaylist(m_menuTrackPlId, m_menuTrack.id);
            m_library.save();
            ImGui::CloseCurrentPopup();
        }
        if (ImGui::Button("Fermer", ImVec2(w, h))) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

void AppUI::renderPlaylistMenuModal() {
    if (m_openPlaylistMenu) {
        ImGui::OpenPopup("###PlaylistMenuModal");
        m_openPlaylistMenu = false;
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("###PlaylistMenuModal", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) {
        auto pl = m_library.getPlaylist(m_menuPlId);
        ImGui::Text("%s", pl ? pl->name.c_str() : "Playlist");
        ImGui::Separator();

        float w = dp(260.0f);
        float h = dp(44.0f);
        if (ImGui::Button("Renommer", ImVec2(w, h))) {
            if (pl) std::snprintf(m_renamePlBuf, sizeof(m_renamePlBuf), "%s", pl->name.c_str());
            m_openRenamePlModal = true;
            ImGui::CloseCurrentPopup();
        }
        if (ImGui::Button((pl && pl->favorite) ? "Retirer des favorites" : "Mettre en favorite", ImVec2(w, h))) {
            m_library.togglePlaylistFavorite(m_menuPlId);
            m_library.save();
            ImGui::CloseCurrentPopup();
        }
        if (ImGui::Button("Supprimer la playlist", ImVec2(w, h))) {
            m_library.deletePlaylist(m_menuPlId);
            m_library.save();
            auto sums = m_library.playlistSummaries();
            m_selectedPlaylistId = sums.empty() ? "" : sums.front().id;
            ImGui::CloseCurrentPopup();
        }
        if (ImGui::Button("Fermer", ImVec2(w, h))) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

void AppUI::renderRenamePlaylistModal() {
    if (m_openRenamePlModal) {
        ImGui::OpenPopup("###RenamePlModal");
        m_openRenamePlModal = false;
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("###RenamePlModal", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) {
        ImGui::Text("Renommer la playlist");
        ImGui::SetNextItemWidth(dp(260.0f));
        ImGui::InputText("##RenamePlInput", m_renamePlBuf, sizeof(m_renamePlBuf));
        if (ImGui::Button("Valider", ImVec2(dp(124.0f), dp(42.0f)))) {
            if (m_renamePlBuf[0] != '\0') {
                m_library.renamePlaylist(m_menuPlId, m_renamePlBuf);
                m_library.save();
            }
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Annuler", ImVec2(dp(124.0f), dp(42.0f)))) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}
