#include "media/MediaPlayer.hpp"
#include "platform/AndroidBridge.hpp"
#include "ui/AppLog.hpp"
#include "miniaudio.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

static constexpr float EQ_FREQS[5] = { 60.0f, 230.0f, 910.0f, 3600.0f, 14000.0f };

void MediaPlayer::Biquad::setPeaking(float sampleRate, float freq, float q, float gainDb) {
    if (std::abs(gainDb) < 0.05f) {
        b0 = 1.0f; b1 = 0.0f; b2 = 0.0f; a1 = 0.0f; a2 = 0.0f;
        return;
    }
    float A = std::pow(10.0f, gainDb / 40.0f);
    float w0 = 2.0f * 3.14159265f * freq / sampleRate;
    float cosw = std::cos(w0);
    float sinw = std::sin(w0);
    float alpha = sinw / (2.0f * q);

    float a0 = 1.0f + alpha / A;
    b0 = (1.0f + alpha * A) / a0;
    b1 = (-2.0f * cosw) / a0;
    b2 = (1.0f - alpha * A) / a0;
    a1 = (-2.0f * cosw) / a0;
    a2 = (1.0f - alpha / A) / a0;
}

float MediaPlayer::Biquad::process(float in, int ch) {
    float out = b0 * in + z1[ch];
    z1[ch] = b1 * in - a1 * out + z2[ch];
    z2[ch] = b2 * in - a2 * out;
    return out;
}

void MediaPlayer::Biquad::reset() {
    z1[0] = z1[1] = 0.0f;
    z2[0] = z2[1] = 0.0f;
}

MediaPlayer::MediaPlayer() = default;
MediaPlayer::~MediaPlayer() { shutdown(); }

bool MediaPlayer::init() {
    if (m_audioDevice) return true;

    ma_device* dev = new ma_device();
    ma_device_config cfg = ma_device_config_init(ma_device_type_playback);
    cfg.playback.format = ma_format_f32;
    cfg.playback.channels = 2;
    cfg.sampleRate = 48000;
    cfg.dataCallback = reinterpret_cast<ma_device_data_proc>(&MediaPlayer::audioDataCallback);
    cfg.pUserData = this;

    if (ma_device_init(nullptr, &cfg, dev) != MA_SUCCESS) {
        delete dev;
        std::lock_guard<std::mutex> lock(m_errMutex);
        m_lastError = "Failed to initialize Android audio device";
        AppLog::instance().add("[MediaPlayer] " + m_lastError);
        return false;
    }

    m_sampleRate = dev->sampleRate > 0 ? dev->sampleRate : 48000;
    m_channels = dev->playback.channels > 0 ? dev->playback.channels : 2;
    m_audioDevice = dev;
    m_audioRing.resize(static_cast<size_t>(m_sampleRate) * 2 * 2); // 2 seconds stereo ring buffer

    setEqGains({ 0.0f, 0.0f, 0.0f, 0.0f, 0.0f });
    return true;
}

void MediaPlayer::shutdown() {
    stop();
    if (m_audioDevice) {
        ma_device* dev = static_cast<ma_device*>(m_audioDevice);
        ma_device_uninit(dev);
        delete dev;
        m_audioDevice = nullptr;
    }
}

void MediaPlayer::decoderLoop(std::string path) {
    ma_decoder dec;
    ma_decoder_config decCfg = ma_decoder_config_init(ma_format_f32, 2, m_sampleRate);
    if (ma_decoder_init_file(path.c_str(), &decCfg, &dec) != MA_SUCCESS) {
        m_eofReached.store(true);
        return;
    }

    std::vector<float> chunk(2048 * 2);
    while (!m_stopRequested.load()) {
        double seekReq = m_seekTargetSec.exchange(-1.0);
        if (seekReq >= 0.0) {
            ma_uint64 targetFrame = static_cast<ma_uint64>(seekReq * static_cast<double>(m_sampleRate));
            ma_decoder_seek_to_pcm_frame(&dec, targetFrame);
            m_audioRing.clear();
            m_playedFrames.store(targetFrame);
            m_positionSec.store(seekReq);
            m_eofReached.store(false);
        }

        if (m_eofReached.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
            continue;
        }

        if (m_audioRing.availableWrite() < chunk.size()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }

        ma_uint64 framesRead = 0;
        ma_decoder_read_pcm_frames(&dec, chunk.data(), 2048, &framesRead);
        if (framesRead > 0) {
            m_audioRing.push(chunk.data(), static_cast<size_t>(framesRead) * 2);
        } else {
            m_eofReached.store(true);
        }
    }

    ma_decoder_uninit(&dec);
}

bool MediaPlayer::open(const std::string& uriOrPath, bool /*preferAudioOnly*/) {
    stop();

    if (uriOrPath.empty()) {
        std::lock_guard<std::mutex> lock(m_errMutex);
        m_lastError = "Empty path";
        return false;
    }

    bool isHttp = (uriOrPath.rfind("http://", 0) == 0 || uriOrPath.rfind("https://", 0) == 0);
    if (!isHttp) {
        // Probe with miniaudio first (MP3, WAV, FLAC)
        ma_decoder probe;
        ma_decoder_config decCfg = ma_decoder_config_init(ma_format_f32, 2, m_sampleRate);
        if (ma_decoder_init_file(uriOrPath.c_str(), &decCfg, &probe) == MA_SUCCESS) {
            ma_uint64 lengthFrames = 0;
            double dur = 0.0;
            if (ma_decoder_get_length_in_pcm_frames(&probe, &lengthFrames) == MA_SUCCESS && lengthFrames > 0) {
                dur = static_cast<double>(lengthFrames) / static_cast<double>(m_sampleRate);
            }
            ma_decoder_uninit(&probe);

            {
                std::lock_guard<std::mutex> lock(m_eqMutex);
                for (auto& b : m_eqBands) b.reset();
            }

            m_audioRing.clear();
            m_useAndroidPlayer.store(false);
            m_stopRequested.store(false);
            m_eofReached.store(false);
            m_seekTargetSec.store(-1.0);
            m_playedFrames.store(0);
            m_positionSec.store(0.0);
            m_durationSec.store(dur);
            m_fadeMult.store(1.0f);
            m_ended.store(false);
            m_open.store(true);
            m_playing.store(true);
            m_paused.store(false);

            m_decoderThread = std::thread(&MediaPlayer::decoderLoop, this, uriOrPath);
            if (m_audioDevice) {
                ma_device_start(static_cast<ma_device*>(m_audioDevice));
            }
            return true;
        }
    }

    // Native Android MediaPlayer for HTTP streams & M4A/AAC/OGG/MP4/WebM
    if (AndroidBridge::androidMediaOpen(uriOrPath)) {
        m_useAndroidPlayer.store(true);
        m_fadeMult.store(1.0f);
        AndroidBridge::androidMediaSetVolume(m_muted.load() ? 0.0f : std::clamp(m_volume.load(), 0.0f, 1.0f));
        m_ended.store(false);
        m_open.store(true);
        m_playing.store(true);
        m_paused.store(false);
        return true;
    }

    std::lock_guard<std::mutex> lock(m_errMutex);
    m_lastError = "Cannot open media: " + uriOrPath;
    AppLog::instance().add("[MediaPlayer] " + m_lastError);
    return false;
}

void MediaPlayer::play() {
    if (!m_open.load()) return;
    m_paused.store(false);
    m_playing.store(true);
    m_fadeMult.store(1.0f);
    if (m_useAndroidPlayer.load()) {
        AndroidBridge::androidMediaPlay();
        AndroidBridge::androidMediaSetVolume(m_muted.load() ? 0.0f : std::clamp(m_volume.load(), 0.0f, 1.0f));
    } else if (m_audioDevice) {
        ma_device_start(static_cast<ma_device*>(m_audioDevice));
    }
}

void MediaPlayer::pause() {
    if (!m_open.load()) return;
    m_paused.store(true);
    if (m_useAndroidPlayer.load()) {
        AndroidBridge::androidMediaPause();
    }
}

void MediaPlayer::togglePlayPause() {
    if (!m_open.load()) return;
    if (m_paused.load()) play();
    else pause();
}

void MediaPlayer::stop() {
    m_stopRequested.store(true);
    if (m_decoderThread.joinable()) {
        m_decoderThread.join();
    }
    if (m_audioDevice) {
        ma_device_stop(static_cast<ma_device*>(m_audioDevice));
    }
    if (m_useAndroidPlayer.exchange(false)) {
        AndroidBridge::androidMediaStop();
    }
    m_audioRing.clear();
    m_playing.store(false);
    m_paused.store(false);
    m_open.store(false);
    m_positionSec.store(0.0);
    m_durationSec.store(0.0);
    m_playedFrames.store(0);
}

void MediaPlayer::seek(double seconds) {
    if (!m_open.load()) return;
    double dur = durationSeconds();
    if (dur > 0.0) seconds = std::clamp(seconds, 0.0, dur);
    else if (seconds < 0.0) seconds = 0.0;

    if (m_useAndroidPlayer.load()) {
        AndroidBridge::androidMediaSeek(seconds);
        return;
    }

    m_seekTargetSec.store(seconds);
}

void MediaPlayer::setVolume(float volume) {
    m_volume.store(std::clamp(volume, 0.0f, 1.5f));
    if (m_useAndroidPlayer.load()) {
        AndroidBridge::androidMediaSetVolume(m_muted.load() ? 0.0f : std::clamp(volume * m_fadeMult.load(), 0.0f, 1.0f));
    }
}

void MediaPlayer::setExtraGainDb(float db) {
    m_extraGainDb.store(std::clamp(db, -12.0f, 12.0f));
}

void MediaPlayer::setMuted(bool muted) {
    m_muted.store(muted);
    if (m_useAndroidPlayer.load()) {
        AndroidBridge::androidMediaSetVolume(muted ? 0.0f : std::clamp(m_volume.load() * m_fadeMult.load(), 0.0f, 1.0f));
    }
}

void MediaPlayer::setFadeMultiplier(float mult) {
    m_fadeMult.store(std::clamp(mult, 0.0f, 1.0f));
    if (m_useAndroidPlayer.load()) {
        AndroidBridge::androidMediaSetVolume(m_muted.load() ? 0.0f : std::clamp(m_volume.load() * m_fadeMult.load(), 0.0f, 1.0f));
    }
}

void MediaPlayer::setEqGains(const std::array<float, 5>& gainsDb) {
    std::lock_guard<std::mutex> lock(m_eqMutex);
    float sr = static_cast<float>(m_sampleRate > 0 ? m_sampleRate : 48000);
    for (int i = 0; i < 5; ++i) {
        m_eqBands[i].setPeaking(sr, EQ_FREQS[i], 1.2f, std::clamp(gainsDb[i], -12.0f, 12.0f));
    }
}

void MediaPlayer::setAudioMixer(float preampDb, float balance, float stereoWidth, bool monoMix, bool softLimiter) {
    m_preampDb.store(std::clamp(preampDb, -12.0f, 12.0f));
    m_balance.store(std::clamp(balance, -1.0f, 1.0f));
    m_stereoWidth.store(std::clamp(stereoWidth, 0.0f, 2.0f));
    m_monoMix.store(monoMix);
    m_softLimiter.store(softLimiter);
}

bool MediaPlayer::isPlaying() const {
    if (m_useAndroidPlayer.load()) return AndroidBridge::androidMediaIsPlaying();
    return m_playing.load() && !m_paused.load();
}

bool MediaPlayer::consumeEnded() {
    if (m_useAndroidPlayer.load()) return AndroidBridge::androidMediaConsumeEnded();
    return m_ended.exchange(false);
}

double MediaPlayer::positionSeconds() const {
    if (m_useAndroidPlayer.load()) return AndroidBridge::androidMediaPositionSeconds();
    return m_positionSec.load();
}

double MediaPlayer::durationSeconds() const {
    if (m_useAndroidPlayer.load()) return AndroidBridge::androidMediaDurationSeconds();
    return m_durationSec.load();
}

std::string MediaPlayer::lastError() const {
    std::lock_guard<std::mutex> lock(m_errMutex);
    return m_lastError;
}

void MediaPlayer::audioDataCallback(void* pDevice, void* pOutput, const void* /*pInput*/, uint32_t frameCount) {
    ma_device* dev = static_cast<ma_device*>(pDevice);
    if (!dev || !dev->pUserData || !pOutput) return;
    static_cast<MediaPlayer*>(dev->pUserData)->fillAudioOutput(static_cast<float*>(pOutput), frameCount);
}

void MediaPlayer::fillAudioOutput(float* output, uint32_t frameCount) {
    const size_t totalSamples = static_cast<size_t>(frameCount) * 2;
    std::memset(output, 0, totalSamples * sizeof(float));

    if (m_useAndroidPlayer.load() || !m_playing.load() || m_paused.load() || !m_open.load()) {
        return;
    }

    size_t poppedSamples = m_audioRing.pop(output, totalSamples);
    ma_uint64 framesRead = poppedSamples / 2;

    if (framesRead == 0) {
        if (m_eofReached.load()) {
            m_playing.store(false);
            m_ended.store(true);
        }
        return;
    }

    uint64_t newFrames = m_playedFrames.fetch_add(framesRead) + framesRead;
    m_positionSec.store(static_cast<double>(newFrames) / static_cast<double>(m_sampleRate));

    const float vol = m_muted.load() ? 0.0f : (m_volume.load() * m_fadeMult.load());
    const float extraGain = std::pow(10.0f, (m_extraGainDb.load() + m_preampDb.load()) / 20.0f);
    const float totalGain = vol * extraGain;
    const float bal = m_balance.load();
    const float leftGain = (bal > 0.0f) ? (1.0f - bal) : 1.0f;
    const float rightGain = (bal < 0.0f) ? (1.0f + bal) : 1.0f;
    const float width = m_stereoWidth.load();
    const bool mono = m_monoMix.load();
    const bool limiter = m_softLimiter.load();

    std::lock_guard<std::mutex> eqLock(m_eqMutex);
    for (ma_uint64 f = 0; f < framesRead; ++f) {
        float l = output[f * 2 + 0];
        float r = output[f * 2 + 1];

        for (int b = 0; b < 5; ++b) {
            l = m_eqBands[b].process(l, 0);
            r = m_eqBands[b].process(r, 1);
        }

        if (mono) {
            float m = 0.5f * (l + r);
            l = r = m;
        } else if (std::abs(width - 1.0f) > 0.01f) {
            float mid = 0.5f * (l + r);
            float side = 0.5f * (l - r) * width;
            l = mid + side;
            r = mid - side;
        }

        l *= totalGain * leftGain;
        r *= totalGain * rightGain;

        if (limiter) {
            l = std::tanh(l);
            r = std::tanh(r);
        } else {
            l = std::clamp(l, -1.0f, 1.0f);
            r = std::clamp(r, -1.0f, 1.0f);
        }

        output[f * 2 + 0] = l;
        output[f * 2 + 1] = r;
    }
}
