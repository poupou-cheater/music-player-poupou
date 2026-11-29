#pragma once

#include <string>
#include <utility>
#include <vector>

struct HttpResponse {
    int statusCode = 0;
    std::string body;
    std::string error;
};

namespace AndroidBridge {

void init(void* javaVm, void* activityObj, const std::string& filesDir, const std::string& cacheDir);

const std::string& filesDir();
const std::string& cacheDir();

// HTTP & Network (backed by Android HttpURLConnection / ConnectivityManager)
bool isNetworkAvailable();
HttpResponse httpGet(const std::string& url, const std::vector<std::pair<std::string, std::string>>& headers = {});
HttpResponse httpPost(const std::string& url, const std::string& body,
                      const std::vector<std::pair<std::string, std::string>>& headers = {});
bool downloadFile(const std::string& url, const std::string& destPath,
                  const std::vector<std::pair<std::string, std::string>>& headers = {});

// UI / System
void pickAudioFile();
void setSoftKeyboardVisible(bool visible);

// Native Android MediaPlayer fallback for HTTP streams & M4A/AAC/OGG/MP4
bool androidMediaOpen(const std::string& uriOrPath);
void androidMediaPlay();
void androidMediaPause();
void androidMediaStop();
void androidMediaSeek(double seconds);
void androidMediaSetVolume(float volume);
bool androidMediaIsPlaying();
bool androidMediaConsumeEnded();
double androidMediaPositionSeconds();
double androidMediaDurationSeconds();

} // namespace AndroidBridge
