// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "AudioTypes.h"
#include "IAudioDriver.h"
#include "IPluginProcessor.h"

#include <QString>

#include <atomic>
#include <array>
#include <cstdint>
#include <memory>

class AudioEngine {
public:
    AudioEngine();
    ~AudioEngine();

    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;

    bool start(const AudioConfig& config, QString* error = nullptr);
    void stop();

    bool isRunning() const;
    AudioConfig config() const;
    QString driverName() const;

    double dspLoad() const;
    uint64_t xruns() const;
    bool takeConfigChange(int* sampleRate, int* blockFrames);
    double latencyMs() const;
    double streamTimeSeconds() const;
    uint64_t framesProcessed() const;

    void setTestToneEnabled(bool enabled);
    bool testToneEnabled() const;

    void setProcessor(IPluginProcessor* processor);
    IPluginProcessor* processor() const;

    void enqueueMidi(const HostMidiEvent& event);

private:
    static std::unique_ptr<IAudioDriver> createDriver(AudioDriverType type);
    void processAudio(const float* const* input,
                      float* const* output,
                      uint32_t frames,
                      const HostMidiEvent* driverEvents,
                      uint32_t driverEventCount);

    std::unique_ptr<IAudioDriver> m_driver;
    AudioConfig m_config;
    bool m_running = false;
    std::atomic<bool> m_testTone{false};
    std::atomic<double> m_dspLoad{0.0};
    std::atomic<uint64_t> m_framesProcessed{0};
    std::atomic<IPluginProcessor*> m_processor{nullptr};

    static constexpr uint32_t kMidiQueueCapacity = 1024;
    std::array<HostMidiEvent, kMidiQueueCapacity> m_midiQueue{};
    std::atomic<uint32_t> m_midiWrite{0};
    std::atomic<uint32_t> m_midiRead{0};
    double m_tonePhase = 0.0;
    double m_toneGain = 0.0;
    double m_sampleRate = 48000.0;
};
