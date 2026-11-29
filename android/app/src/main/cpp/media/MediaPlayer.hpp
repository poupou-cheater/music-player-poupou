#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class MediaPlayer {
public:
    MediaPlayer();
    ~MediaPlayer();

    bool init();
    void shutdown();

    bool open(const std::string& uriOrPath, bool preferAudioOnly = false);
    void play();
    void pause();
    void togglePlayPause();
    void stop();
    void seek(double seconds);

    void setVolume(float volume); // 0.0 .. 1.5 (0% .. 150%)
    float volume() const { return m_volume.load(); }
    void setExtraGainDb(float db);
    void setMuted(bool muted);
    bool isMuted() const { return m_muted.load(); }
    void setFadeMultiplier(float mult); // 0.0 .. 1.0 (used by Sleep Timer fade-out)

    // 5-band Equalizer (60Hz, 230Hz, 910Hz, 3.6kHz, 14kHz) in dB (-12 .. +12)
    void setEqGains(const std::array<float, 5>& gainsDb);
    void setAudioMixer(float preampDb, float balance, float stereoWidth, bool monoMix, bool softLimiter);

    bool isPlaying() const { return m_playing.load() && !m_paused.load(); }
    bool isPaused() const { return m_paused.load(); }
    bool isOpen() const { return m_open.load(); }
    bool hasVideo() const { return false; }
    bool consumeEnded();

    double positionSeconds() const;
    double durationSeconds() const { return m_durationSec.load(); }
    std::string lastError() const;

private:
    struct Biquad {
        float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
        float z1[2] = {0, 0};
        float z2[2] = {0, 0};

        void setPeaking(float sampleRate, float freq, float q, float gainDb);
        float process(float in, int ch);
        void reset();
    };

    static void audioDataCallback(void* pDevice, void* pOutput, const void* pInput, uint32_t frameCount);
    void fillAudioOutput(float* output, uint32_t frameCount);

    void* m_audioDevice = nullptr;
    void* m_decoder = nullptr;
    bool m_decoderReady = false;
    std::mutex m_decoderMutex;

    uint32_t m_sampleRate = 48000;
    uint32_t m_channels = 2;

    std::mutex m_eqMutex;
    std::array<Biquad, 5> m_eqBands;

    std::atomic<bool> m_open{false};
    std::atomic<bool> m_playing{false};
    std::atomic<bool> m_paused{false};
    std::atomic<bool> m_ended{false};

    std::atomic<float> m_volume{0.85f};
    std::atomic<float> m_extraGainDb{0.0f};
    std::atomic<bool> m_muted{false};
    std::atomic<float> m_fadeMult{1.0f};

    std::atomic<float> m_preampDb{0.0f};
    std::atomic<float> m_balance{0.0f};
    std::atomic<float> m_stereoWidth{1.0f};
    std::atomic<bool> m_monoMix{false};
    std::atomic<bool> m_softLimiter{true};

    std::atomic<double> m_positionSec{0.0};
    std::atomic<double> m_durationSec{0.0};
    std::atomic<uint64_t> m_playedFrames{0};

    mutable std::mutex m_errMutex;
    std::string m_lastError;
};
